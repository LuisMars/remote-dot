// SPDX-License-Identifier: GPL-3.0-or-later
#include "teach.h"
#include "edit.h"
#include "faces.h"
#include "pick.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

#define PAGES      2                      // of standard slots, as layout_pages_all counts them
#define STEPS      (PAGES * PLACED_MAX)   // the most a walk can have
#define SENDS_MORE 3
#define QUIET_MS   300    // frames closer than this are one press, as learner_feed counts them
#define RELEASE_MS 700    // of listening without the held signal, before it counts as a new press
#define ECHO_MS    400    // two presses that match stay on the button for this long
#define FRAME_MIN  11     // and shorter ones are nothing
#define PART_US    6000   // the wave stops at a longer space
#define SILENT_MS  10000  // of listening with nothing heard, and the prompt takes turns with what may be wrong,
#define TURN_MS    2500   // each this long
#define PROMPT_X   164    // the bar, right of the arrow's target
#define PROMPT_W   266
#define NARROW_W   168    // of it beside "Copy"
#define SHORT_H    130    // half a joined rocker under this has no room for the small sign
#define SIGN_END   59     // where its + ends, from its outer end; the - ends at MINUS_END
#define MINUS_END  44
#define SMALL_END  20     // the half of the small sign that reaches into a tall one
#define ASIDE      28     // how far a tall one's small sign moves, to lie wholly in the quieter half

enum {   // what a button does; below STEPS, it is that step of the walk
    W_DONE = STEPS, W_SKIP, W_KIND, W_OK = W_KIND + KIND_COUNT, W_MIX, W_COPY, W_RETRY, W_SEND, W_LATER, W_YES, W_NO, W_AGAIN,
    W_RELEARN, W_ADD, W_SHOW
};

// HOLD: the walk, shown a moment longer before the test. FINISHED: what next, once the walk is over.
// COPY: choosing another remote's button for the lit one. COPYING: chosen, and waiting for the worker.
typedef enum { OFF, CHOOSE, FULL, WALK, HOLD, COPY, COPYING, FINISHED, SAVE_FAILED, NO_IR, AIM, ASK, OFFER } Phase;

typedef struct { const Slot *slot; Placed at; uint8_t page; } Step;

static struct {
    Phase phase;
    Remote *remote;
    bool fresh;          // not in the library yet
    int index;           // of an existing one
    bool single, from_menu;   // one named button rather than the walk; where going back leads
    bool complete;       // entered to change a button, with nothing left to teach
    char id[LABEL_MAX + 2];
    Slot named;
    Step walk[STEPS];    // every slot of the kind, in reading order
    Placed skip[PAGES];  // each page's More cell
    int steps, lit, page, choice;   // lit: a step, -1 when all are done; choice: the D-pad's kind, or -1
    uint32_t skipped;    // a bit a step
    Learner learner;
    bool unwanted;       // the outstanding listen was cancelled
    bool unsaved, had;   // the lit button is not on flash; had: it was taught before, as in `before`
    bool copied;         // what is being saved is a copy, which needs no test
    bool narrow;         // the bar has "Copy" in it
    bool on_copy;        // the D-pad is on "Copy"
    const Remote *source;
    int source_at;
    bool stored;         // a button reached flash
    Button before;
    bool test_due, failed;   // failed: the test send
    const Signal *sent;
    Signal held[2], last;   // what a button still held would send, and the last signal heard (n 0: none new)
    int held_n;
    uint32_t since;         // when the held signal was last heard, or listening began again
    uint32_t quiet_from;    // the last signal of any kind, or the start of the wait for one
    int turn;               // what the bar says of the silence, as nothing_heard() gave it
    const char *same;       // the other button that already sends what was just heard, or NULL
    Signal echo[2];         // a learned button's two matching presses
    int echo_step;          // the step they are drawn on, or -1
    uint32_t echo_until;
    lv_obj_t *echo_wave;
    uint8_t sends;          // as it was before any test
    Feel lamp;           // what the LED last showed
    int cue;             // a Feel to play once the screen has changed, or -1
    uint32_t quiet;      // until then, FEEL_WAITING would cut a cue short
    lv_obj_t *prompt, *wave, *name, *other;  // other: the button that sends the same, when the bar cannot say
    bool ready;          // ir_ready() as the screen last showed it
} t;

_Static_assert(STEPS <= 8 * sizeof t.skipped, "a step needs a bit");

// ---- feedback ----

static void say(Feel what)   // teach_tick plays it, after the screen has changed
{
    t.cue = what;
    t.lamp = what;
    uint32_t ms = what == FEEL_LEARNED ? 800 : what == FEEL_DONE ? 1200 : what == FEEL_UNCLEAR ? 1500 : 0;
    if (ms) t.quiet = (lv_tick_get() + ms) | 1;   // 0 is no wait at all
}

static bool passed(uint32_t at) { return !at || (int32_t)(lv_tick_get() - at) >= 0; }

// Turns off the blue of a listen. The other cues go out by themselves.
static void dark(void)
{
    if (t.lamp != FEEL_WAITING && t.lamp != FEEL_AGAIN) return;
    t.lamp = FEEL_IDLE;
    t.cue = -1;
    feel(FEEL_IDLE);
}

// ---- the walk ----

static const char *id_of(int step) { return t.walk[step].slot->id; }
static Button *taught(int step) { return remote_button(t.remote, id_of(step)); }
static bool listening(void)
{
    return t.phase == WALK && t.lit >= 0 && screen_busy() == JOB_LISTEN && !t.unwanted && ir_ready();
}

static void cancel(void)
{
    if (screen_busy() != JOB_LISTEN || t.unwanted) return;
    t.unwanted = true;
    cancel_listen();
}

// Listens whenever a button is lit and nothing else is out.
static bool listen(void)
{
    if (t.phase != WALK || t.lit < 0 || screen_busy() >= 0) return false;
    t.unwanted = false;
    t.since = lv_tick_get();   // while nobody listened, nothing was let go
    screen_submit((Job){.kind = JOB_LISTEN});
    return true;
}

// A button can stay down long after it was heard: from here on its signal is not a new press.
static void hold(const Signal *signals, int count)
{
    for (int i = 0; i < count; i++) t.held[i] = signals[i];
    t.held_n = count;
}

static bool matches(const Signal *s, const Signal *any, int count)
{
    for (int i = 0; i < count; i++)
        if (signal_match(s, &any[i])) return true;
    return false;
}

// Whether s is the held button still: all of it, a repeat heard from partway, or all of it after one, when
// what was held had itself been cut.
static bool still_held(const Signal *s)
{
    for (int i = 0; i < t.held_n; i++)
        if (signal_match(s, &t.held[i]) || signal_is_tail(s, &t.held[i]) || signal_is_tail(&t.held[i], s))
            return true;
    return false;
}

// 0: the prompt's turn; else what to say of a signal that does not come.
static int nothing_heard(void)
{
    if (!listening()) return 0;
    uint32_t quiet = lv_tick_elaps(t.quiet_from);
    if (quiet < SILENT_MS) return 0;
    return (int)((quiet - SILENT_MS) / TURN_MS % 3 + 1) % 3;
}

// Lights a step. What was already on its way for the old one is not wanted.
static void light_step(int step)
{
    if (t.last.n) hold(&t.last, 1);
    t.last.n = 0;
    t.same = NULL;
    if (step == t.echo_step) t.echo_step = -1;
    learner_start(&t.learner, false);
    cancel();
    t.quiet_from = lv_tick_get();
    t.phase = WALK;
    t.lit = step;
    t.page = t.walk[step].page;
    t.skipped &= ~(1u << step);
    t.on_copy = false;
}

// The next step after `from`, round to the start, that is neither taught nor skipped; -1 when there is none.
static int next_step(int from)
{
    for (int k = 1; k <= t.steps; k++) {
        int i = (from + k) % t.steps;
        if (!taught(i) && !(t.skipped >> i & 1)) return i;
    }
    return -1;
}

static void leave(void);
static int pages(void) { return t.walk[t.steps - 1].page + 1; }

static void advance(void)
{
    t.on_copy = false;
    if (t.single) {   // the one button is done with
        leave();
        return;
    }
    int step = next_step(t.lit);
    if (step < 0 && t.complete) {   // back to choosing what to change
        cancel();
        dark();
        t.phase = WALK;
        t.lit = -1;
        screen_changed();
        return;
    }
    if (step >= 0) {
        light_step(step);
        listen();
        screen_changed();
        return;
    }
    cancel();
    t.phase = FINISHED;
    t.lit = -1;
    t.choice = -1;
    screen_changed();
    if (t.remote->count) say(FEEL_DONE);
    else dark();
}

// The slots as layout_place_all draws them when everything is taught, with a named button to make room
// for Skip.
static void plan(Kind kind)
{
    Remote *all = calloc(1, sizeof *all);
    assert(all);
    all->kind = kind;
    static const Signal any = {.n = 1, .us = {500}};
    for (int i = 0; i < LAYOUTS[kind].count; i++) remote_set(all, LAYOUTS[kind].slots[i].id, &any, 1);
    remote_set(all, "x:skip", &any, 1);
    t.steps = 0;
    assert(layout_pages_all(all) <= PAGES);
    for (int page = 0; page < layout_pages_all(all); page++) {
        Placed p[PLACED_MAX];
        int n = layout_place_all(all, page, p), first = t.steps;
        for (int i = 0; i < n; i++) {
            if (!p[i].slot) {
                t.skip[page] = p[i];
                continue;
            }
            int at = t.steps++;
            assert(at < STEPS);
            for (; at > first && (t.walk[at - 1].at.y > p[i].y ||
                                  (t.walk[at - 1].at.y == p[i].y && t.walk[at - 1].at.x > p[i].x)); at--)
                t.walk[at] = t.walk[at - 1];
            t.walk[at] = (Step){p[i].slot, p[i], (uint8_t)page};
        }
    }
    free(all);
}

static void begin(Remote *r, bool fresh, int index)
{
    t.single = t.complete = false;
    t.remote = r;
    t.fresh = fresh;
    t.index = index;
    t.test_due = true;   // nothing has been taught and tried: copies came from elsewhere
    for (int i = 0; i < r->count; i++) t.test_due &= r->buttons[i].sends != 0;
    t.failed = t.unsaved = t.stored = t.copied = t.on_copy = false;
    t.skipped = 0;
    t.unwanted = screen_busy() == JOB_LISTEN;   // one from before
    t.held_n = t.last.n = 0;
    t.same = NULL;
    t.echo_step = -1;
    t.sends = r->sends;
    t.page = 0;
    t.prompt = t.wave = NULL;
    t.phase = WALK;
}

static void walk_from_start(Remote *r, bool fresh, int index)
{
    begin(r, fresh, index);
    plan(r->kind);
    t.lit = t.steps - 1;
    advance();
}

void teach_button(Remote *r, bool fresh, int index, const char *name, bool from_menu)
{
    begin(r, fresh, index);
    t.single = true;
    t.from_menu = from_menu;
    snprintf(t.id, sizeof t.id, "x:%s", name);
    t.named = (Slot){t.id, t.id + 2, false, false};
    t.walk[0] = (Step){&t.named, {&t.named, 101, 72, 300, 204}, 0};
    t.steps = 1;
    light_step(0);
    listen();
    screen_changed();
}

// ---- adding and leaving ----

void teach_reset(void)
{
    if (t.phase != OFF && t.fresh) free(t.remote);
    memset(&t, 0, sizeof t);
    t.lamp = FEEL_IDLE;
    t.cue = -1;
}

bool teach_on(void) { return t.phase != OFF; }

void teach_add(void)
{
    t.phase = screen_library()->count >= REMOTES_MAX ? FULL : CHOOSE;
    t.fresh = false;
    t.choice = -1;
}

// Again, from Edit: the first button still to teach is lit, or none, and a tap chooses one.
void teach_learn(Remote *r, int index)
{
    begin(r, false, index);
    plan(r->kind);
    int first = next_step(t.steps - 1);
    if (first >= 0) {
        light_step(first);
        listen();
    } else {
        t.complete = true;
        t.lit = -1;
    }
    screen_changed();
}

static bool taken(const char *name)
{
    const Library *lib = screen_library();
    for (int i = 0; i < lib->count; i++)
        if (!strcasecmp(lib->items[i]->name, name)) return true;
    return false;
}

// mix: a remote of no kind, filled by ticking.
static void create(Kind kind, bool mix)
{
    const Library *lib = screen_library();
    Remote *r = calloc(1, sizeof *r);
    assert(r);
    r->kind = kind;
    r->sends = 1;
    for (int i = 0; i < lib->count; i++)
        if (lib->items[i]->order >= r->order) r->order = lib->items[i]->order + 1;
    if (kind == OTHER) {   // it has no layout to walk: its name and its buttons are typed
        t.phase = OFF;
        if (mix) edit_new_mix(r);
        else edit_new_remote(r);
        return;
    }
    snprintf(r->name, sizeof r->name, "%s", LAYOUTS[kind].name);
    for (int i = 2; taken(r->name); i++) snprintf(r->name, sizeof r->name, "%s %d", LAYOUTS[kind].name, i);
    walk_from_start(r, true, 0);
}

static void enter_library(void)
{
    Library *lib = screen_library();
    t.index = lib->count;
    lib->items[lib->count++] = t.remote;
    t.fresh = false;
}

// Done: what was saved is kept and opens. A new remote with nothing on it was never there.
static void leave(void)
{
    if (t.phase == CHOOSE || t.phase == FULL) {
        t.phase = OFF;
        screen_home();
        return;
    }
    cancel();
    dark();
    if (t.unsaved && t.phase == SAVE_FAILED) {   // or it would look learned until the Dot restarts
        if (t.had) *taught(t.lit) = t.before;
        else remote_remove(t.remote, id_of(t.lit));
    }
    // three was only being tried, or could not be stored
    if (t.phase == ASK || t.phase == AIM || t.phase == SAVE_FAILED) t.remote->sends = t.sends;
    t.phase = OFF;
    if (t.fresh && !t.remote->count) {
        if (t.single) {   // back to its name, so that nothing typed is lost
            edit_add_button(t.remote, true, 0, false, t.id + 2);
            return;
        }
        free(t.remote);
        screen_home();
        return;
    }
    if (t.fresh) enter_library();
    if (!t.single) screen_open(t.index);
    else if (t.stored) screen_named(t.index, t.id);
    else if (t.from_menu && taught(0)) edit_button(t.remote, t.index, t.id);   // being taught again
    else if (t.from_menu) edit_open(t.remote, t.index);
    else screen_named(t.index, NULL);
}

static void add_button(void)
{
    dark();
    t.phase = OFF;
    if (t.fresh && t.remote->count) enter_library();
    edit_add_button(t.remote, t.fresh, t.index, false, "");
    t.fresh = false;
}

// ---- jobs ----

static void save(void) { screen_submit((Job){.kind = JOB_SAVE, .remote = t.remote}); }

static void send(void)
{
    t.failed = false;
    int sends = button_sends(t.remote, taught(t.lit));
    screen_submit((Job){.kind = JOB_SEND, .remote = t.remote, .signal = t.sent, .sends = sends});
    screen_changed();
}

// The label of another button that sends one of these, or NULL.
static const char *taken_by(const Signal *signals, int count)
{
    for (int i = 0; i < t.remote->count; i++) {
        const Button *b = &t.remote->buttons[i];
        if (is(b->id, id_of(t.lit))) continue;
        for (int j = 0; j < b->count; j++) {
            if (!matches(&b->signal[j], signals, count)) continue;
            const Layout *layout = &LAYOUTS[t.remote->kind];
            for (int k = 0; k < layout->count; k++)
                if (is(layout->slots[k].id, b->id)) return layout->slots[k].label;
            return b->id + 2;   // a named one
        }
    }
    return NULL;
}

// second: the press that matched the first, to be seen under it; NULL when one was enough.
static void learned(const Signal *second)
{
    t.echo_step = second ? t.lit : -1;
    if (second) {
        t.echo[0] = t.learner.heard[0];
        t.echo[1] = *second;
        t.echo_until = lv_tick_get() + ECHO_MS;
    }
    hold(t.learner.heard, t.learner.count);
    t.last.n = 0;
    t.same = NULL;
    const Button *old = taught(t.lit);
    t.had = old != NULL;
    if (old) t.before = *old;
    t.copied = false;
    bool ok = remote_set(t.remote, id_of(t.lit), t.learner.heard, t.learner.count);
    assert(ok);   // no kind has more slots than a remote has room
    (void)ok;
    t.unsaved = true;
    save();
    screen_changed();
    say(FEEL_LEARNED);
}

static void refresh(void);

// Another remote's button for the lit one, saved as a taught one is.
static void put_copy(void)
{
    const Button *old = taught(t.lit);
    t.had = old != NULL;
    if (old) t.before = *old;
    bool ok = remote_copy(t.remote, id_of(t.lit), t.source, t.source_at);
    assert(ok);
    (void)ok;
    t.copied = t.unsaved = true;
    t.on_copy = false;
    t.echo_step = -1;
    t.phase = WALK;
    save();
    screen_changed();
    say(FEEL_LEARNED);
}

// Goes on listening for the same button.
static void go_on(void)
{
    listen();
    refresh();
}

static void heard(const Answer *a)
{
    static Signal s;
    bool wanted = t.phase == WALK && t.lit >= 0 && !t.unwanted && !a->cancelled;
    // a cancelled listen may bring what it had heard, which counts only as held
    bool frame = (a->ok || a->cancelled) && a->n < SIGNAL_MAX && signal_set(&s, a->us, a->n) && s.n >= FRAME_MIN;
    t.unwanted = false;
    if (a->ok && a->n) t.quiet_from = lv_tick_get();
    if (!wanted) {
        if (frame && !still_held(&s)) hold(&s, 1);   // heard too late to be used
        go_on();
        return;
    }
    if (!a->ok) {
        t.phase = NO_IR;
        screen_changed();
        say(FEEL_FAILED);
        return;
    }
    if (frame) {
        if (still_held(&s)) {
            if (lv_tick_elaps(t.since) < RELEASE_MS) {
                go_on();
                return;
            }
            t.held_n = 0;
        }
        t.last = s;
    }
    // after "Same as", the same again is meant; anything else starts over
    if (t.same && (frame || a->n >= SIGNAL_MAX)) {
        if (frame && matches(&s, t.learner.heard, t.learner.count)) {
            learned(t.learner.count == 1 ? &s : NULL);
            return;
        }
        t.same = NULL;
        learner_start(&t.learner, false);
    } else if (t.same) {
        go_on();
        return;
    }
    bool pressed = !(t.learner.seen && a->at_ms - t.learner.last_ms < QUIET_MS) && a->n >= FRAME_MIN;
    bool second = t.learner.state == LEARN_AGAIN || t.learner.state == LEARN_THIRD;
    LearnState state = learner_feed(&t.learner, a->us, a->n, a->at_ms);
    if (state == LEARN_SAVED) {
        t.same = taken_by(t.learner.heard, t.learner.count);
        if (!t.same) {
            learned(second && t.learner.count == 1 ? &s : NULL);
            return;
        }
        hold(t.learner.heard, t.learner.count);
        t.last.n = 0;
        go_on();
        say(FEEL_UNCLEAR);
        return;
    }
    go_on();
    if (pressed) say(state == LEARN_AGAIN || state == LEARN_THIRD ? FEEL_AGAIN : FEEL_UNCLEAR);
}

void teach_answer(const Answer *a)
{
    if (a->kind == JOB_LISTEN) heard(a);
    else if (a->kind == JOB_SAVE) {
        if (!a->ok) {
            t.phase = SAVE_FAILED;
            screen_changed();
            say(FEEL_FAILED);
            return;
        }
        t.unsaved = false;
        t.stored = true;
        t.sends = t.remote->sends;
        t.phase = WALK;
        if (t.copied || (!t.test_due && !(t.single && t.echo_step >= 0))) advance();
        else {
            t.phase = t.echo_step >= 0 ? HOLD : AIM;
            screen_changed();
        }
    } else if (a->kind == JOB_SEND) {
        t.failed = !a->ok;
        if (a->ok) t.phase = ASK;
        else if (t.remote->sends > 1) t.phase = AIM;   // there is nothing to ask about
        screen_changed();
        say(a->ok ? FEEL_SENT : FEEL_FAILED);
    }
}

static void place_wave(lv_obj_t *wave, const Placed *p, bool big);

// Ends the look at two matching presses, once the save is over too.
static void end_echo(void)
{
    if (t.echo_step < 0 || (int32_t)(lv_tick_get() - t.echo_until) < 0) return;
    if (t.echo_step == t.lit && screen_busy() == JOB_SAVE) return;
    int step = t.echo_step;
    t.echo_step = -1;
    if (t.phase == HOLD && !t.test_due) {
        advance();
    } else if (t.phase == HOLD) {
        t.phase = AIM;
        screen_changed();
    } else if (t.echo_wave && lv_obj_has_state(lv_obj_get_parent(t.echo_wave), LV_STATE_USER_4)) {
        screen_changed();   // a rocker's half goes back to its tint, and its small sign may return
    } else if (t.echo_wave) {
        place_wave(t.echo_wave, &t.walk[step].at, step == t.lit);
        lv_obj_invalidate(t.echo_wave);
    }
}

void teach_tick(void)
{
    end_echo();
    if (t.phase == COPYING && screen_busy() < 0) put_copy();
    bool news = listen();
    if (ir_ready() != t.ready) t.ready = !t.ready, news = true, t.quiet_from = lv_tick_get();
    if (nothing_heard() != t.turn) t.turn = nothing_heard(), news = true;
    if (news) refresh();   // the screen first, then the light
    if (listening() && t.lamp != FEEL_WAITING && t.lamp != FEEL_AGAIN && passed(t.quiet))
        say(FEEL_WAITING);
    if (t.cue >= 0) feel((Feel)t.cue);
    t.cue = -1;
}

// ---- input ----

// "Copy" is there for a lit button of a layout, when another remote has something to copy.
static bool can_copy(void) { return !t.single && t.lit >= 0 && pick_any(t.remote); }

// Back to listening for the lit button, or on to putting the chosen one there.
static void picked(Pick result)
{
    if (result == PICK_GOES_ON) return;
    if (result == PICK_DONE) {
        t.source = pick_chosen(0, &t.source_at);
        t.phase = COPYING;
    } else {
        t.phase = WALK;
        t.on_copy = false;
        t.quiet_from = lv_tick_get();
        listen();
    }
    screen_changed();
}

void teach_tap(int what)
{
    if (t.phase == COPY) {
        picked(pick_tap(what));
        return;
    }
    if (t.phase == COPYING && what != W_DONE) return;
    if (what == W_DONE || what == W_OK) leave();
    else if (what < STEPS) {
        if (what == t.lit) return;
        light_step(what);
        listen();
        screen_changed();
    } else if (what == W_SKIP && t.lit < 0 && pages() > 1) {   // More
        t.page ^= 1;
        screen_changed();
    } else if (what == W_SKIP && t.lit < 0) leave();   // Finish
    else if (what == W_SKIP) {
        t.skipped |= 1u << t.lit;
        cancel();
        advance();
    } else if (what >= W_KIND && what < W_KIND + KIND_COUNT) create((Kind)(what - W_KIND), false);
    else if (what == W_MIX) create(OTHER, true);
    else if (what == W_ADD) add_button();
    else if (what == W_COPY) {
        if (t.phase != WALK || !can_copy()) return;
        cancel();
        dark();
        pick_start(t.remote, false);
        t.phase = COPY;
        screen_changed();
    }
    else if (what == W_SHOW) {
        t.phase = WALK;
        screen_changed();
    }
    else if (what == W_RETRY && t.phase == SAVE_FAILED) {
        t.phase = WALK;
        save();
        screen_changed();
    } else if (what == W_RETRY) {
        t.phase = WALK;
        t.quiet_from = lv_tick_get();
        listen();
        screen_changed();
    } else if (what == W_SEND) {
        t.sent = button_next(taught(t.lit));
        send();
    } else if (what == W_AGAIN) send();
    else if (what == W_LATER) {
        t.test_due = false;
        t.remote->sends = t.sends;
        advance();
    } else if (what == W_YES) {
        t.test_due = false;
        t.phase = WALK;
        save();
        screen_changed();
    } else if (what == W_NO && t.remote->sends == 1) {
        t.remote->sends = SENDS_MORE;
        send();
    } else if (what == W_NO) {
        t.remote->sends = t.sends;
        t.phase = OFFER;
        screen_changed();
    } else if (what == W_RELEARN) {
        light_step(t.lit);
        listen();
        screen_changed();
    }
}

// The button the D-pad moves to. Left and right follow the walk, so that they reach every button. Up and
// down go straight, and past the edge of a page to the next one over.
static int beside(Key key)
{
    if (key == K_LEFT || key == K_RIGHT) return (t.lit + (key == K_RIGHT ? 1 : t.steps - 1)) % t.steps;
    int dy = key == K_UP ? -1 : 1;
    const Placed *from = &t.walk[t.lit].at;
    int best = -1, cost = 0;
    for (int i = 0; i < t.steps; i++) {
        const Placed *to = &t.walk[i].at;
        int along = (to->y + to->h / 2 - from->y - from->h / 2) * dy;
        int across = abs(to->x + to->w / 2 - from->x - from->w / 2);
        // across: within the two buttons' own reach, so that a press goes straight
        if (t.walk[i].page != t.page || along <= 0 || across >= (from->w + to->w) / 2) continue;
        if (best < 0 || along + 2 * across < cost) best = i, cost = along + 2 * across;
    }
    for (int i = dy > 0 ? 0 : t.steps - 1; best < 0 && i >= 0 && i < t.steps; i += dy)
        if (t.walk[i].page == t.page + dy) best = i;
    return best;
}

#define MIX KIND_COUNT   // its place among the choices of Add remote

// Two by two, with Other in a column of its own to their right, under Mix when there is that.
static void choose(Key key)
{
    bool mix = pick_any(NULL);
    if (key == K_BACK) teach_tap(W_OK);
    else if (t.choice < 0) t.choice = 0;
    else if (key == K_ACTION) teach_tap(t.choice == MIX ? W_MIX : W_KIND + t.choice);
    else if (t.choice == OTHER || t.choice == MIX) {
        if (key == K_LEFT) t.choice = mix && t.choice == OTHER ? 3 : 1;
        else if (mix && (key == K_UP || key == K_DOWN)) t.choice = key == K_UP ? MIX : OTHER;
    } else if (key == K_RIGHT && t.choice % 2) t.choice = mix && t.choice < 2 ? MIX : OTHER;
    else if (key == K_LEFT || key == K_RIGHT) t.choice ^= 1;
    else t.choice ^= 2;
    if (t.phase == CHOOSE) screen_changed();
}

// "All done": the D-pad only moves. Finish and Add button side by side, Show buttons under them.
static void point(Key key)
{
    if (t.choice < 0) t.choice = 0;
    else if (key == K_DOWN) t.choice = 2;
    else if (key == K_UP) t.choice = t.choice == 2 ? 0 : t.choice;
    else if (t.choice < 2) t.choice = key == K_RIGHT;
    screen_changed();
}

// Up from the top row of the first page is "Copy", when it is there: the D-pad's way to it.
static bool above_is_copy(Key key)
{
    if (key != K_UP || !can_copy()) return false;
    return beside(key) < 0;   // the top of the first page: from a later one, up goes back a page
}

void teach_key(Key key)
{
    static const struct { int action, back, up; } KEYS[] = {
        [FULL] = {W_OK, W_OK, -1},          [SAVE_FAILED] = {W_RETRY, W_DONE, -1},
        [NO_IR] = {W_RETRY, W_DONE, -1},    [AIM] = {W_SEND, W_LATER, -1},
        [ASK] = {W_YES, W_NO, W_AGAIN},     [OFFER] = {W_RELEARN, W_LATER, -1},
        [HOLD] = {-1, W_DONE, -1},
    };
    int what = -1;
    if (t.phase == COPY) {
        feel(FEEL_PRESS);
        picked(pick_key(key));
        return;
    }
    if (t.phase == WALK && !t.single && key != K_BACK) {
        if (t.on_copy ? key != K_ACTION : above_is_copy(key)) {   // onto "Copy", or off it
            t.on_copy = !t.on_copy;
            feel(FEEL_PRESS);
            screen_changed();
            return;
        }
        if (t.on_copy) {
            feel(FEEL_PRESS);
            teach_tap(W_COPY);
            return;
        }
    }
    if (t.phase == COPYING && key != K_BACK) return;
    if (t.phase == CHOOSE) {
        feel(FEEL_PRESS);
        choose(key);
        return;
    }
    if (t.phase == FINISHED && key != K_ACTION && key != K_BACK) {
        feel(FEEL_PRESS);
        point(key);
        return;
    } else if (t.phase == FINISHED) {   // blue is the blue button, Finish, until the D-pad has chosen
        static const int choices[] = {W_DONE, W_ADD, W_SHOW};
        what = key == K_ACTION && t.choice >= 0 ? choices[t.choice] : W_DONE;
    } else if (t.phase == COPYING) {
        what = W_DONE;
    } else if (t.phase == WALK && t.single) {
        what = key == K_BACK ? W_DONE : -1;
    } else if (t.phase == WALK) {
        if (key == K_BACK) what = W_DONE;
        else if (key == K_ACTION) what = W_SKIP;
        else if (t.lit >= 0) what = beside(key);
        else {   // all done: back into the walk, on the page shown
            what = 0;
            while (t.walk[what].page != t.page) what++;
        }
    } else what = key == K_ACTION ? KEYS[t.phase].action : key == K_BACK ? KEYS[t.phase].back
                  : key == K_UP ? KEYS[t.phase].up : -1;
    if (what < 0) return;
    feel(FEEL_PRESS);
    teach_tap(what);
}

// ---- screens ----

// The first capture up to its first long space: the time the wave's width stands for.
static uint32_t wave_length(const Signal *s, int *marks_end)
{
    uint32_t total = 0;
    int i = 0;
    while (i < s->n && (i % 2 == 0 || s->us[i] <= PART_US)) total += s->us[i++];
    if (marks_end) *marks_end = i;
    return total;
}

static void bar(lv_layer_t *layer, lv_color_t colour, int x1, int y1, int x2, int y2)
{
    lv_draw_rect_dsc_t rect;
    lv_draw_rect_dsc_init(&rect);
    rect.bg_color = colour;
    lv_area_t a = {x1, y1, x2, y2};
    lv_draw_rect(layer, &rect, &a);
}

// One row of pulses, a bar per mark; a flat line without a signal.
static void row(lv_layer_t *layer, const Signal *s, uint32_t scale, lv_color_t colour, const lv_area_t *a,
                int y, int h)
{
    int width = lv_area_get_width(a);
    if (!s) {
        bar(layer, colour, a->x1, y + h / 2 - 1, a->x2, y + h / 2 + 1);
        return;
    }
    int end;
    wave_length(s, &end);
    uint32_t at = 0;
    for (int i = 0; i < end && at < scale; i++) {
        if (i % 2 == 0) {
            int from = (int)((uint64_t)at * width / scale), to = (int)((uint64_t)(at + s->us[i]) * width / scale);
            if (to > width) to = width;
            bar(layer, colour, a->x1 + from, y, a->x1 + (to > from ? to - 1 : from), y + h - 1);
        }
        at += s->us[i];
    }
}

// The lit button's wave shows the presses as they are heard; a taught one keeps its own, quietly.
static void draw_wave(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    int step = (int)(intptr_t)lv_event_get_user_data(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    if (step == t.echo_step) {
        int h = (lv_area_get_height(&a) - 6) / 2;
        lv_color_t colour = lv_color_hex(step == t.lit ? skin->bg : skin->tint_text);
        uint32_t scale = wave_length(&t.echo[0], NULL);
        for (int i = 0; i < 2; i++) row(layer, &t.echo[i], scale, colour, &a, a.y1 + i * (h + 6), h);
        return;
    }
    bool joined = lv_obj_has_state(lv_obj_get_parent(o), LV_STATE_USER_4);
    if (step != t.lit) {
        if (joined || !taught(step)) return;   // the light moved and the screen has not been drawn again yet
        const Signal *s = &taught(step)->signal[0];
        row(layer, s, wave_length(s, NULL), lv_color_hex(skin->muted), &a, a.y1, lv_area_get_height(&a));
        return;
    }
    int h = (lv_area_get_height(&a) - 6) / 2, shown = t.learner.count;
    lv_color_t ink = lv_color_hex(skin->bg);
    uint32_t scale = shown ? wave_length(&t.learner.heard[0], NULL) : 0;
    for (int i = 0; i < shown; i++) row(layer, &t.learner.heard[i], scale, ink, &a, a.y1 + i * (h + 6), h);
    if (joined && !shown && listening()) row(layer, NULL, 0, ink, &a, a.y1, lv_area_get_height(&a));
    else if (shown < 2 && listening()) row(layer, NULL, 0, ink, &a, a.y1 + shown * (h + 6), h);
}

// Two rows high for the lit button and for two matching presses, else a small quiet line.
static void place_wave(lv_obj_t *wave, const Placed *p, bool big)
{
    bool tall = p->h > 120, up;
    lv_obj_t *key = lv_obj_get_parent(wave);
    lv_obj_set_size(wave, p->w - 24, big ? tall ? 34 : 28 : 12);
    if (lv_obj_has_state(key, LV_STATE_USER_4)) {   // half a joined rocker: in the middle of what its sign leaves
        rocker(p->slot->id, &up);
        int high = lv_obj_get_style_height(key, 0), size = big ? tall ? 34 : 28 : 12;
        int from = up ? SIGN_END : MINUS_END, to = small_sign(key) ? high - SMALL_END : high;
        int y = (from + to - size) / 2;   // from the outer end
        lv_obj_set_pos(wave, 12, up ? y : high - y - size);
    } else lv_obj_set_pos(wave, 12, p->h - (big ? tall ? 46 : 38 : 30));
}

// The other half of a step's rocker on the page shown, or NULL.
static const Placed *other_of(int step)
{
    const Placed *other = NULL;
    for (int i = 0; !other && i < t.steps; i++)
        if (t.walk[i].page == t.page) other = other_half(&t.walk[i].at, 1, &t.walk[step].at);
    return other;
}

// 2 the one being taught, 1 taught, 0 not yet: what a step's button looks like.
static int look_of_step(int step) { return step == t.lit ? 2 : taught(step) != NULL; }

// What a joined rocker changes stays between its two halves while they look alike. Two looks would cut it
// in two colours: a tall one then moves it into the quieter half, and a short one, where the prompt has named
// the key, does without. A short one also gives up the room to a wave.
static void place_small(lv_obj_t *o, const Placed *p, int step, int its)
{
    int mine = look_of_step(step), theirs = look_of_step(its);
    bool wave = mine == 2 || theirs == 2 || step == t.echo_step || its == t.echo_step;
    bool low = lv_obj_get_style_height(o, 0) < SHORT_H;
    lv_obj_t *small = small_sign(o);
    if (low ? wave || mine != theirs : mine > theirs || (mine != theirs && step == t.echo_step)) {
        lv_obj_delete(small);
    } else if (mine != theirs) {
        bool up;
        rocker(p->slot->id, &up);
        lv_obj_set_y(small, lv_obj_get_style_y(small, 0) + (up ? -ASIDE : ASIDE));
    }
}

static void slot_button(int step)
{
    const Placed *p = &t.walk[step].at;
    bool is_lit = step == t.lit, known = taught(step) != NULL;
    lv_obj_t *o = screen_button(step, is_lit ? LOOK_ACTION : known ? LOOK_SOLID : LOOK_QUIET, p->x, p->y, p->w, p->h);
    const Placed *other = other_of(step);
    if (other) {
        rocker_half(o, p, other);
        int its = step;
        for (int i = 0; i < t.steps; i++)
            if (t.walk[i].page == t.page && &t.walk[i].at == other) its = i;
        place_small(o, p, step, its);
    } else {   // the face sits higher when there is a wave under it, which is taller when lit
        int under = is_lit || step == t.echo_step ? p->h > 120 ? 48 : 40 : 30;
        lv_obj_t *front = box(o, 0, 0, p->w, is_lit || known ? p->h - under : p->h);   // no wave, no room for one
        lv_obj_set_state_trickle(front, true);   // so that icons turn dark with their button
        face(front, t.walk[step].slot);
    }
    // a taught half of a rocker says so by its tint alone
    if (!is_lit && (!known || (other && step != t.echo_step))) return;
    lv_obj_t *wave = box(o, 0, 0, 0, 0);
    place_wave(wave, p, is_lit || step == t.echo_step);
    if (step == t.echo_step) t.echo_wave = wave;
    lv_obj_add_event_cb(wave, draw_wave, LV_EVENT_DRAW_MAIN_END, (void *)(intptr_t)step);
    if (is_lit) t.wave = wave;
}

static int width_of(const char *s, const lv_font_t *font)
{
    lv_point_t size;
    lv_text_get_size(&size, s, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}

// Whether the other button's name is too long to follow "Same as" in the bar, even closed up.
static bool same_is_long(void)
{
    if (!t.same) return false;
    if (t.narrow) return width_of(t.same, &kui_font_button) > NARROW_W;   // a line of its own, under "Same as"
    char out[48];
    snprintf(out, sizeof out, "Same as %s", t.same);
    return width_of(out, &kui_font_button) - (int)strlen(out) > PROMPT_W;
}

// "Press Netflix", or what to say instead when a typed name is too long for the bar. Beside "Copy", the
// name goes under the verb when the two do not fit in a line.
static const char *about(char *out, size_t cap, const char *verb, const char *otherwise)
{
    snprintf(out, cap, "%s %s", verb, t.walk[t.lit].slot->label);
    if (t.narrow && width_of(out, &kui_font_button) > NARROW_W) out[strlen(verb)] = '\n';
    return t.single && width_of(out, &kui_font_button) > PROMPT_W ? otherwise : out;
}

static const char *prompt(char *out, size_t cap, uint32_t *colour)
{
    *colour = skin->text;
    if (screen_busy() == JOB_SAVE || t.phase == COPYING) return "Saving...";
    if (t.lit < 0) return "Tap one to change it";   // "a button" does not fit the bar
    if (t.phase == HOLD) return "Learned";
    if (!listening()) {
        *colour = skin->muted;
        return ir_ready() ? "One moment..." : "Getting ready...";
    }
    int silent = nothing_heard();
    if (silent) {
        *colour = skin->accent;
        if (silent == 2) return "Nothing heard.\nIs it infrared?";
        return t.narrow ? "Aim at the\ntop edge" : "Aim at the top edge";
    }
    if (t.same) {
        *colour = skin->accent;
        if (same_is_long()) return t.single ? "Same as another" : "Same as a named one";
        snprintf(out, cap, "Same as %s", t.same);
        if (t.narrow && width_of(out, &kui_font_button) > NARROW_W) out[strlen("Same as")] = '\n';
        return out;
    }
    switch (t.learner.state) {
    case LEARN_AGAIN: return "Press it again";
    case LEARN_THIRD: return "Press it once more";
    case LEARN_UNCLEAR: *colour = skin->accent; return "Unclear. Try again";
    case LEARN_TOO_LONG: *colour = skin->accent; return "Too long to copy";
    default: return about(out, cap, "Press", "Press the button");
    }
}

// Up to two lines, in the smaller face: beside "Copy", where the bar has less room, and for what is too long.
static void set_two(lv_obj_t *o, const char *s, uint32_t colour, int width)
{
    lv_point_t size;
    lv_text_get_size(&size, s, &kui_font_button, 0, 0, width, LV_TEXT_FLAG_NONE);
    int most = 2 * lv_font_get_line_height(&kui_font_button), tight = 0;
    if (size.y > most) {   // closed up before it is cut
        tight = -1;
        lv_text_get_size(&size, s, &kui_font_button, tight, 0, width, LV_TEXT_FLAG_NONE);
    }
    int high = size.y < most ? size.y : most;
    lv_obj_set_width(o, width);
    lv_obj_set_style_text_letter_space(o, tight, 0);
    lv_obj_set_style_text_font(o, &kui_font_button, 0);
    lv_obj_set_style_text_color(o, lv_color_hex(colour), 0);
    lv_obj_set_pos(o, PROMPT_X, ARROW_Y - high / 2);
    lv_label_set_long_mode(o, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(o, high);
    lv_label_set_text(o, s);
}

// One line in the bar, smaller and then tighter only if it cannot fit; a name too long even so is cut.
static void set_line(lv_obj_t *o, const char *s, uint32_t colour)
{
    if (t.narrow || strchr(s, '\n')) {
        set_two(o, s, colour, t.narrow ? NARROW_W : PROMPT_W);
        return;
    }
    lv_obj_set_width(o, PROMPT_W);
    lv_point_t size;
    lv_text_get_size(&size, s, &kui_font_name, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    const lv_font_t *font = size.x <= PROMPT_W ? &kui_font_name : &kui_font_button;
    lv_text_get_size(&size, s, &kui_font_button, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    // the longest, "Same as Channel down", keeps its words by closing them up
    lv_obj_set_style_text_letter_space(o, size.x > PROMPT_W && font == &kui_font_button ? -1 : 0, 0);
    lv_obj_set_style_text_font(o, font, 0);
    lv_obj_set_style_text_color(o, lv_color_hex(colour), 0);
    lv_obj_set_pos(o, PROMPT_X, ARROW_Y - lv_font_get_line_height(font) / 2);
    lv_label_set_long_mode(o, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(o, lv_font_get_line_height(font));
    lv_label_set_text(o, s);
}

static lv_obj_t *line(const char *s, uint32_t colour)
{
    lv_obj_t *o = text(lv_screen_active(), "", &kui_font_name, PROMPT_W);
    set_line(o, s, colour);
    return o;
}

// Under the one button's own name, the name of another that sends the same and is too long for the bar.
static void show_other(void)
{
    if (!t.other) return;
    bool on = same_is_long();
    char like[LABEL_MAX + 8] = "";
    if (on) snprintf(like, sizeof like, "like %s", t.same);
    lv_label_set_text(t.other, like);
    lv_obj_align(t.name, on ? LV_ALIGN_TOP_MID : LV_ALIGN_CENTER, 0, on ? 6 : 0);
}

// The same screen with news in it, so that a finger on it is not let down.
static void refresh(void)
{
    if (t.phase != WALK || !t.prompt) return;
    char buffer[48];
    uint32_t colour;
    const char *s = prompt(buffer, sizeof buffer, &colour);
    set_line(t.prompt, s, colour);
    show_other();
    if (t.wave) lv_obj_invalidate(t.wave);
}

static lv_obj_t *word_button(int what, Look look, const char *s, int x, int y, int w, int h)
{
    lv_obj_t *o = screen_button(what, look, x, y, w, h);
    put_word(o, s, &kui_font_name);
    return o;
}

// The one named button, large, with its name in full.
static void named_button(void)
{
    const Placed *p = &t.walk[0].at;
    lv_obj_t *o = screen_button(0, LOOK_ACTION, p->x, p->y, p->w, p->h);
    lv_obj_t *front = box(o, 0, 0, p->w, p->h - 46);
    lv_obj_set_state_trickle(front, true);   // so that the icon turns with its button
    name_text(front, t.named.label, &kui_font_title, p->w - 40, 2, &t.name);
    t.other = text(front, "", &kui_font_button, p->w - 24);
    lv_label_set_long_mode(t.other, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(t.other, 2 * lv_font_get_line_height(&kui_font_button));
    lv_obj_align(t.other, LV_ALIGN_BOTTOM_MID, 0, -5);
    show_other();
    t.wave = box(o, 0, 0, 0, 0);
    place_wave(t.wave, p, true);
    if (t.echo_step == 0) t.echo_wave = t.wave;
    lv_obj_add_event_cb(t.wave, draw_wave, LV_EVENT_DRAW_MAIN_END, (void *)0);
    if (t.phase != HOLD) word_button(W_DONE, LOOK_SECOND, "Cancel", 101, 292, 300, 92);
}

static void finished_screen(void)
{
    screen_arrow(W_DONE);
    line("All done", skin->text);
    char count[32];
    int n = t.remote->count;
    if (n) snprintf(count, sizeof count, "%d button%s learned", n, n > 1 ? "s" : "");
    headline(n ? count : "No buttons learned");
    lv_obj_t *finish = word_button(W_DONE, LOOK_BLUE, "Finish", 63, 164, 184, 120);
    lv_obj_t *add = screen_button(W_ADD, LOOK_KEY, 255, 164, 184, 120);
    put_word(add, "Add button", &kui_font_button);
    lv_obj_t *all[] = {finish, add, word_button(W_SHOW, LOOK_KEY, "Show buttons", 101, 296, 300, 88)};
    for (int i = 0; i < 3; i++) {
        focusable(all[i]);
        lv_obj_set_state(all[i], LV_STATE_CHECKED, i == t.choice);
    }
}

static void walk_screen(void)
{
    char buffer[48];
    uint32_t colour;
    screen_arrow(W_DONE);
    t.narrow = can_copy();
    const char *s = prompt(buffer, sizeof buffer, &colour);
    t.prompt = line(s, colour);
    if (t.narrow) lv_obj_set_state(screen_pill(W_COPY, "Copy", false), LV_STATE_CHECKED, t.on_copy);
    if (t.single) {
        named_button();
        return;
    }
    for (int i = 0; i < t.steps; i++)
        if (t.walk[i].page == t.page) slot_button(i);
    const Placed *p = &t.skip[t.page];
    const char *word = t.lit >= 0 ? "Skip" : pages() > 1 ? "More" : "Finish";   // the arrow is Done
    if (is(word, "More")) more_face(screen_button(W_SKIP, LOOK_BLUE, p->x, p->y, p->w, p->h));
    else word_button(W_SKIP, LOOK_BLUE, word, p->x, p->y, p->w, p->h);
}

static void choose_screen(void)
{
    screen_arrow(W_OK);
    line("Add remote", skin->text);
    bool mix = pick_any(NULL);
    if (mix) {   // ticked from the other remotes
        lv_obj_t *o = screen_button(W_MIX, LOOK_KEY, 362, 68, 100, 155);
        focusable(o);
        lv_obj_align(icon_on(o, icon(ICON_PLUS)), LV_ALIGN_CENTER, 0, -22);
        lv_obj_align(text(o, "Mix", &kui_font_name, LV_SIZE_CONTENT), LV_ALIGN_CENTER, 0, 30);
        lv_obj_set_state(o, LV_STATE_CHECKED, t.choice == MIX);
    }
    for (int i = 0; i < KIND_COUNT; i++) {   // as Home has them: two by two, and a column
        lv_obj_t *o = i == OTHER ? screen_button(W_KIND + i, LOOK_KEY, 362, mix ? 231 : 68, 100, mix ? 155 : 318)
                                 : screen_button(W_KIND + i, LOOK_KEY, 40 + i % 2 * 161, 68 + i / 2 * 163, 153, 155);
        focusable(o);
        lv_obj_align(icon_on(o, kind_icon((Kind)i, false)), LV_ALIGN_CENTER, 0, -22);
        lv_obj_align(text(o, LAYOUTS[i].name, &kui_font_name, LV_SIZE_CONTENT), LV_ALIGN_CENTER, 0, 30);
        lv_obj_set_state(o, LV_STATE_CHECKED, i == t.choice);
    }
}

void teach_build(void)
{
    t.narrow = false;
    t.prompt = t.wave = t.echo_wave = t.name = t.other = NULL;
    char name[64];
    const char *test = t.phase >= AIM ? about(name, sizeof name, "Test", "Test the button") : "";
    switch (t.phase) {
    case CHOOSE: choose_screen(); break;
    case FULL:
        screen_arrow(W_OK);
        line("Add remote", skin->text);
        headline("16 remotes is the limit");
        word_button(W_OK, LOOK_BLUE, "OK", 101, 230, 300, 110);
        break;
    case WALK:
    case HOLD:
    case COPYING: walk_screen(); break;
    case COPY: pick_build(); break;
    case FINISHED: finished_screen(); break;
    case SAVE_FAILED:
    case NO_IR:
        screen_arrow(W_DONE);
        if (t.phase == NO_IR)
            headline("Infrared is not available");
        else {
            headline("Could not save");
            if (t.unsaved) {
                snprintf(name, sizeof name, "%s is not stored yet", t.walk[t.lit].slot->label);
                words(name, &kui_font_button, skin->muted, 251, 160, 420);
            }
        }
        word_button(W_RETRY, LOOK_BLUE, "Try again", 101, 236, 300, 120);
        break;
    case AIM:
        screen_arrow(W_DONE);
        line(screen_busy() == JOB_SEND ? "Sending..." : test, skin->text);
        headline("Aim the top edge\nat the device");
        if (t.failed) words("Not sent. Try again", &kui_font_button, skin->accent, 251, 184, 360);
        word_button(W_SEND, LOOK_BLUE, "Send test", 101, 200, 300, 92);
        word_button(W_LATER, LOOK_SECOND, "Not now", 101, 300, 300, 88);
        break;
    case ASK:
        screen_arrow(W_DONE);
        line(screen_busy() == JOB_SEND ? "Sending..." : test, skin->text);
        headline("Did it react?");
        if (t.failed) words("Not sent. Try again", &kui_font_button, skin->accent, 251, 146, 360);
        else if (t.remote->sends > 1) words("Sent 3 times now", &kui_font_button, skin->muted, 251, 146, 360);
        word_button(W_YES, LOOK_BLUE, "Yes", 63, 164, 184, 120);
        word_button(W_NO, LOOK_SECOND, "No", 255, 164, 184, 120);
        lv_obj_t *again = screen_button(W_AGAIN, LOOK_KEY, 101, 296, 300, 88);
        put_word(again, "Send again", &kui_font_name);
        break;
    case OFFER:
        screen_arrow(W_DONE);
        line(test, skin->text);
        headline("Still no reaction");
        word_button(W_RELEARN, LOOK_BLUE, "Learn it again", 101, 200, 300, 92);
        word_button(W_LATER, LOOK_SECOND, "Not now", 101, 300, 300, 88);
        break;
    default: break;
    }
}
