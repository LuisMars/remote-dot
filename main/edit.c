// SPDX-License-Identifier: GPL-3.0-or-later
// A change is made only when its job can be submitted at once, so that no job ever reads a remote that is
// being changed or freed. A change that fails is taken back.
#include "edit.h"
#include "faces.h"
#include "pick.h"
#include "teach.h"
#include "typing.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

#define TITLE_X 164   // the bar, right of the arrow's target
#define TITLE_W 260
#define TWO_LINES_W 224   // two lines reach the top of the glass, where the corner starts sooner
#define ROW_X   61
#define ROW_W   380
#define ROW_H   88
#define TILE_W  205   // as on the page of named buttons
#define TILE_H  96
#define ASK_W   186   // a remote's tile under the question about a new tag
#define ASK_H   104
#define ASK_TALL 216  // and when there are no more than two
#define SKIP_Y  292   // Not now, below them

// The rows of Edit, from the top, then what else can be tapped. A button in a list is B_FIRST and its index.
enum { R_TEACH, R_ADD, R_NAMED, R_KEYS, R_RENAME, R_SENDS, R_FLIP, R_LINK, R_UNLINK, R_PICK, R_RESTORE, R_DELETE, ROWS };
enum { E_BACK = ROWS, E_OK, E_CANCEL, E_DELETE, E_AGAIN, E_RENAME, E_REMOVE, E_MOVE, E_RETRY, E_SKIP, E_OLD, E_OTHER, B_FIRST };

typedef enum {
    OFF, MENU, FULL, NAME_BUTTON, NAME_REMOTE, RENAME_REMOTE, RENAME_BUTTON,
    NAMED, ONE, PICK, CONFIRM, BUSY, FAILED, RESULT, TAG_WAIT, TAG_OFFER,
    // how to add a button; one of another remote's, being chosen; those of a mix, being ticked; and a
    // named button being moved
    ADD_HOW, COPY, TICK, MOVE,
    // what the Dot's six send, and the choice for one of them
    KEYS, KEY_PICK
} State;

typedef enum { OP_RENAME, OP_RENAME_BUTTON, OP_SENDS, OP_FLIP, OP_DELETE_BUTTON, OP_DELETE, OP_RESTORE, OP_LINK, OP_UNLINK, OP_COPY, OP_MIX, OP_MOVE, OP_KEY } Op;

static struct {
    State state;
    Remote *remote;
    bool fresh, from_menu;
    int index;
    bool mix;                // the new remote is filled by ticking
    int place;               // where the button being moved would go, among the named ones
    Key key;                 // the one of the Dot's a button is being chosen for
    const Remote *source;    // what is being copied
    int source_at;
    int row, cell, choice;   // the D-pad's: a row or -1, a button of a list, and Cancel or Delete
    int menu_y, list_y;      // how far the lists are scrolled
    lv_obj_t *column;
    char id[LABEL_MAX + 2];  // the button being handled, "" for the remote
    State from;              // where a question, or a change, was started
    Op op;
    bool pending;            // the change waits for another job to end
    char value[LABEL_MAX + 2], old[LABEL_MAX + 2];   // a new name or id, and what it replaces
    Button removed;
    char keys[K_NONE][LABEL_MAX + 2];   // and what the Dot's buttons sent
    int at, count;           // where removed was; how many remotes there were before a restore
    const char *result, *note;
    char said[64];
    // tags
    bool unlink;                 // the question is about the tags, not a deletion
    char tag[TAG_MAX];           // the one being linked
    char unlinked[TAGS_MAX][TAG_MAX];
    Remote *owner;               // had the tag before, and is saved after the new one
    bool moving;                 // the save out is one that takes the tag from another remote
    bool already, moved;         // the tag was this remote's before; or came from another, named in said
    bool offered, linked;        // asked about a new tag; and whether it got linked
    State under;                 // what the question is over, with its remote
    Remote *under_remote;
    int under_index, ask_cell, ask_from, ask_y;
    bool reader;                 // the tag reader answered, as the screen waiting for a tag last showed
} e;

void edit_reset(void)
{
    if (e.fresh) free(e.remote);
    memset(&e, 0, sizeof e);
    typing_reset();
}

bool edit_on(void) { return e.state != OFF; }

static void go(State state)
{
    e.state = state;
    screen_changed();
}

static void hold(Remote *r, int index)
{
    e.remote = r;
    e.index = index;
    e.fresh = false;
    e.from_menu = true;
}

void edit_open(Remote *r, int index)
{
    hold(r, index);
    e.row = -1;
    e.menu_y = 0;
    go(MENU);
}

void edit_button(Remote *r, int index, const char *id)
{
    hold(r, index);
    snprintf(e.id, sizeof e.id, "%s", id);
    e.row = -1;
    go(ONE);
}

static bool is_named(const char *id) { return !strncmp(id, "x:", 2); }

static int named(const Remote *r)
{
    int n = 0;
    for (int i = 0; i < r->count; i++) n += is_named(r->buttons[i].id);
    return n;
}

// What a button is called.
static const char *label_of(const Remote *r, const char *id) { return button_label(r->kind, id); }

void edit_add_button(Remote *r, bool fresh, int index, bool from_menu, const char *name)
{
    e.remote = r;
    e.fresh = fresh;
    e.index = index;
    e.from_menu = from_menu;
    // room for every slot of the kind stays free, so that teaching the layout never runs out
    if (named(r) >= BUTTONS_MAX - LAYOUTS[r->kind].count) go(FULL);
    else if (!*name && pick_any(r)) {
        e.row = -1;
        go(ADD_HOW);
    } else {
        typing_start("Button name", name);
        go(NAME_BUTTON);
    }
}

void edit_new_remote(Remote *r)
{
    e.remote = r;
    e.fresh = true;
    e.mix = false;
    typing_start("Remote name", r->name);
    go(NAME_REMOTE);
}

void edit_new_mix(Remote *r)
{
    edit_new_remote(r);
    e.mix = true;
}

// The place of the button e.id among the named ones, a pair counting once.
static int place_of(const Remote *r)
{
    int unit[BUTTONS_MAX], n = named_units(r, unit);
    for (int u = 0; u < n; u++) {
        bool up;
        int other = button_pair(r, unit[u], &up);
        if (is(r->buttons[unit[u]].id, e.id) || (other >= 0 && is(r->buttons[other].id, e.id))) return u;
    }
    return 0;
}

static void copy_as(Remote *r, const char *name, const Remote *from, int at)
{
    char id[LABEL_MAX + 2];
    snprintf(id, sizeof id, "x:%s", name);
    bool ok = remote_copy(r, id, from, at);
    assert(ok);
    (void)ok;
}

// The other half of the i-th chosen, when it is the one chosen after it; else -1.
static int chosen_pair(int i)
{
    int at, next;
    bool up;
    const Remote *from = pick_chosen(i, &at);
    if (i + 1 >= pick_count() || pick_chosen(i + 1, &next) != from) return -1;
    return button_pair(from, at, &up) == next ? next : -1;
}

// Whether another chosen pair changes the same thing as the i-th, so that both have to say whose they are.
static bool pair_clashes(int i)
{
    int at;
    const Remote *from = pick_chosen(i, &at);
    char mine[LABEL_MAX], theirs[LABEL_MAX];
    Quantity what = pair_stem(button_label(from->kind, from->buttons[at].id), mine);
    for (int j = 0; j < pick_count(); j++) {
        int other;
        const Remote *r = pick_chosen(j, &other);
        if (j == i || j == i + 1 || chosen_pair(j) < 0) continue;
        if (pair_stem(button_label(r->kind, r->buttons[other].id), theirs) == what &&
            (what != Q_OTHER || !strcasecmp(mine, theirs)))
            return true;
    }
    return false;
}

// What was ticked, in that order. There is no more than a remote holds, so every copy fits.
static void fill_mix(Remote *r)
{
    r->count = 0;
    for (int i = 0; i < pick_count(); i++) {
        int at, other = chosen_pair(i);
        const Remote *from = pick_chosen(i, &at);
        char name[LABEL_MAX], second[LABEL_MAX];
        if (other < 0) {
            copy_name(r, from, at, name);
            copy_as(r, name, from, at);
            continue;
        }
        copy_pair_names(r, from, at, other, pair_clashes(i), name, second);
        copy_as(r, name, from, at);
        copy_as(r, second, from, other);
        i++;
    }
    assert(r->count == pick_count());   // every ticked one, and none over another
    mix_keys(r);
}

// ---- changes ----

// Makes the change in memory, if it can be undone, and submits its job; only once no other job is out.
static void run(void)
{
    if (!e.pending || screen_busy() >= 0) return;
    e.pending = false;
    Remote *r = e.remote;
    Job job = {.kind = JOB_SAVE, .remote = r};
    switch (e.op) {
    case OP_RENAME:
        snprintf(e.old, sizeof e.old, "%s", r->name);
        snprintf(r->name, sizeof r->name, "%.*s", LABEL_MAX - 1, e.value);
        break;
    case OP_RENAME_BUTTON:
        snprintf(e.old, sizeof e.old, "%s", e.id);
        remote_rename(r, e.id, e.value);
        snprintf(e.id, sizeof e.id, "%s", e.value);
        break;
    case OP_SENDS: r->sends = r->sends == 1 ? 3 : 1; break;
    case OP_FLIP: r->flip_mute = !r->flip_mute; break;
    case OP_DELETE_BUTTON:
        e.at = remote_index(e.remote, e.id);
        e.removed = r->buttons[e.at];
        memcpy(e.keys, r->keys, sizeof e.keys);
        remote_remove(r, e.id);
        break;
    case OP_DELETE: job.kind = JOB_DELETE; break;
    case OP_LINK:
        if (e.moving) {
            remote_unlink(e.owner, e.tag);
            job.remote = e.owner;
        } else remote_link(r, e.tag);
        break;
    case OP_UNLINK:
        memcpy(e.unlinked, r->tags, sizeof e.unlinked);
        memset(r->tags, 0, sizeof r->tags);
        break;
    case OP_COPY: {
        char name[LABEL_MAX];
        copy_name(r, e.source, e.source_at, name);
        snprintf(e.id, sizeof e.id, "x:%s", name);
        bool ok = remote_copy(r, e.id, e.source, e.source_at);
        assert(ok);   // Add button says so when there is no room
        (void)ok;
        break;
    }
    case OP_MIX: fill_mix(r); break;
    case OP_KEY:
        memcpy(e.keys, r->keys, sizeof e.keys);
        remote_key(r, e.key, e.value);
        break;
    case OP_MOVE:
        e.at = place_of(r);
        remote_move(r, e.id, e.place);
        break;
    case OP_RESTORE:
        e.count = screen_library()->count;
        job = (Job){.kind = JOB_RESTORE, .library = screen_library()};
        break;
    }
    screen_submit(job);
    screen_changed();
}

static void change(Op op)
{
    e.op = op;
    e.pending = true;
    go(BUSY);
    run();
}

static void undo(void)
{
    Remote *r = e.remote;
    if (e.op == OP_RENAME) snprintf(r->name, sizeof r->name, "%.*s", LABEL_MAX - 1, e.old);
    else if (e.op == OP_RENAME_BUTTON) {
        remote_rename(r, e.id, e.old);
        snprintf(e.id, sizeof e.id, "%s", e.old);
    } else if (e.op == OP_SENDS) r->sends = r->sends == 1 ? 3 : 1;
    else if (e.op == OP_FLIP) r->flip_mute = !r->flip_mute;
    // the old owner's tag stays gone: the new one is saved with it, and it must open that one
    else if (e.op == OP_LINK && !e.moving) remote_unlink(r, e.tag);
    else if (e.op == OP_UNLINK) memcpy(r->tags, e.unlinked, sizeof r->tags);
    else if (e.op == OP_COPY) remote_remove(r, e.id);
    else if (e.op == OP_MIX) r->count = 0;
    else if (e.op == OP_MOVE) remote_move(r, e.id, e.at);
    else if (e.op == OP_KEY) memcpy(r->keys, e.keys, sizeof r->keys);
    else if (e.op == OP_DELETE_BUTTON) {   // back where it was, which is where the page shows it
        memmove(&r->buttons[e.at + 1], &r->buttons[e.at], (size_t)(r->count - e.at) * sizeof r->buttons[0]);
        r->buttons[e.at] = e.removed;
        r->count++;
        memcpy(r->keys, e.keys, sizeof r->keys);
    }
}

static void result(const char *says, const char *note)
{
    e.result = says;
    e.note = note;
    go(RESULT);
}

// The library's remote is gone from the Dot: out of the list and freed.
static void forget(bool backup_kept)
{
    Library *lib = screen_library();
    snprintf(e.said, sizeof e.said, "%s deleted", e.remote->name);
    int at = 0;
    while (lib->items[at] != e.remote) at++;
    memmove(&lib->items[at], &lib->items[at + 1], (size_t)(--lib->count - at) * sizeof lib->items[0]);
    free(e.remote);
    e.remote = NULL;
    result(e.said, backup_kept ? "The backup on the card was not deleted." : NULL);
}

const char *edit_restore_trouble(const StoreResult *store, bool added)
{
    if (store->no_card) return "No card found";
    if (store->backup_failed && (!store->ok || !added)) return "Restore failed. Check SD card";
    return store->ok ? NULL : "Restore failed. Storage error";
}

static void restored(const StoreResult *store)
{
    const Library *lib = screen_library();
    int added = lib->count - e.count;
    for (int i = 0; i < lib->count; i++)
        if (lib->items[i] == e.remote) e.index = i;   // the new ones may sort before it
    const char *says = edit_restore_trouble(store, added > 0);
    if (!says && added) {
        snprintf(e.said, sizeof e.said, "Restored %d remote%s", added, added > 1 ? "s" : "");
        says = e.said;
    } else if (!says)
        says = store->can_restore && lib->count >= REMOTES_MAX ? "16 remotes is the limit" : "Nothing to restore";
    result(says, NULL);
}

// A new remote joins the library once it has been saved.
static void enter_library(void)
{
    if (!e.fresh) return;
    Library *lib = screen_library();
    e.index = lib->count;
    lib->items[lib->count++] = e.remote;
    e.fresh = false;
}

// After Add button: its page of named buttons, with the new one chosen.
static void copied(void)
{
    enter_library();
    go(OFF);
    screen_named(e.index, e.id);
    feel(FEEL_LEARNED);
}

static void mixed(void)
{
    enter_library();
    go(OFF);
    screen_open(e.index);
    feel(FEEL_LEARNED);
}

// ---- tags ----

static void link_result(const char *says, const char *note, bool linked)
{
    e.op = OP_LINK;
    e.linked = linked;
    result(says, note);
}

// Another remote with the tag, or NULL.
static Remote *other_owner(void)
{
    const Library *lib = screen_library();
    for (int i = 0; i < lib->count; i++)
        if (lib->items[i] != e.remote && remote_linked(lib->items[i], e.tag)) return lib->items[i];
    return NULL;
}

// Links e.tag to e.remote, if that can be done, and takes it from every other remote.
static void link_tag(void)
{
    int used = 0;
    for (int i = 0; i < TAGS_MAX; i++) used += *e.remote->tags[i] != 0;
    bool already = remote_linked(e.remote, e.tag);
    if (!tag_valid(e.tag)) link_result("This tag cannot be linked", "Phones and bank cards change their ID.", false);
    else if (!already && used == TAGS_MAX) link_result("4 tags is the limit", "Unlink tags to link another.", false);
    else {
        e.owner = other_owner();
        e.already = already;
        e.moved = !already && e.owner;
        if (e.moved) snprintf(e.said, sizeof e.said, "Tag moved from %s", e.owner->name);
        if (already && !e.owner) link_result("Already linked", "This tag opens it already.", false);
        else {
            e.moving = already;   // nothing to save here: only the others
            change(OP_LINK);
        }
    }
}

// One remote saved: the next that still has the tag, or what came of it.
static void linked(void)
{
    Remote *next = other_owner();
    if (next) {   // saved where it is now; then where it was
        e.owner = next;
        e.moving = true;
        e.pending = true;
        run();
    } else if (e.already) link_result("Already linked", "This tag opens it already.", true);
    else link_result(e.moved ? e.said : "Tag linked", NULL, true);
}

Mood edit_mood(void)
{
    if (e.state == OFF || e.state == MENU || e.state == TAG_WAIT) return MOOD_ACTS;
    if ((e.state >= NAME_BUTTON && e.state <= RENAME_BUTTON) || e.state == CONFIRM || e.state == TAG_OFFER ||
        e.state >= ADD_HOW)
        return MOOD_NEVER;
    return MOOD_LATER;
}

bool edit_awaits_tag(void) { return e.state == TAG_WAIT; }

void edit_tag(const char *tag)
{
    snprintf(e.tag, sizeof e.tag, "%s", tag);
    link_tag();
}

bool edit_offer_tag(const char *tag)
{
    if (e.offered) return false;
    e.offered = true;
    e.under = e.state;
    e.under_remote = e.remote;
    e.under_index = e.index;
    e.ask_cell = e.ask_from = e.ask_y = 0;
    snprintf(e.tag, sizeof e.tag, "%s", tag);
    go(TAG_OFFER);
    return true;
}

// Not now, or it could not be done: back to what the question was over.
static void leave_offer(void)
{
    e.offered = false;
    e.remote = e.under_remote;
    e.index = e.under_index;
    go(e.under);
}

// The named buttons' list, on the one just moved.
static void show_moved(void)
{
    e.cell = 0;
    for (int i = 0; i < e.remote->count && !is(e.remote->buttons[i].id, e.id); i++)
        e.cell += is_named(e.remote->buttons[i].id);
    go(NAMED);
}

// The list of buttons to delete from, or of named ones, if it still has any.
static void list_or_menu(State list)
{
    int left = list == NAMED ? named(e.remote) : e.remote->count;
    e.row = -1;
    go(left ? list : MENU);
}

void edit_answer(const Answer *a)
{
    if (e.state != BUSY) return;
    if (e.op == OP_RESTORE) restored(&a->store);
    else if (!a->ok) {
        undo();
        go(FAILED);
        feel(FEEL_FAILED);
    } else if (e.op == OP_COPY) copied();
    else if (e.op == OP_MIX) mixed();
    else if (e.op == OP_MOVE) {
        show_moved();
    } else if (e.op == OP_KEY) go(KEYS);
    else if (e.op == OP_DELETE) forget(a->store.backup_kept);
    else if (e.op == OP_LINK) linked();
    else if (e.op == OP_RENAME_BUTTON) go(ONE);
    else if (e.op == OP_DELETE_BUTTON) list_or_menu(e.from == ONE ? NAMED : PICK);
    else go(MENU);
}

// ---- names ----

static void named_ok(void)
{
    const char *name = typing_text();
    bool for_remote = e.state == NAME_REMOTE || e.state == RENAME_REMOTE;
    const char *own = e.state == RENAME_BUTTON ? e.id : "";
    if (!*name) {
        typing_error("Enter a name");
    } else if (for_remote ? screen_has_name(name, e.remote) : remote_name_taken(e.remote, name, own)) {
        typing_error("That name is used");
    } else if (e.state == NAME_REMOTE && e.mix) {
        snprintf(e.remote->name, sizeof e.remote->name, "%s", name);
        pick_start(e.remote, true);
        go(TICK);
    } else if (e.state == NAME_REMOTE) {
        snprintf(e.remote->name, sizeof e.remote->name, "%s", name);
        edit_add_button(e.remote, true, 0, false, "");
    } else if (e.state == RENAME_REMOTE) {
        if (is(name, e.remote->name)) go(MENU);
        else {
            snprintf(e.value, sizeof e.value, "%s", name);
            change(OP_RENAME);
        }
    } else if (e.state == RENAME_BUTTON) {
        if (is(name, e.id + 2)) go(ONE);
        else {
            snprintf(e.value, sizeof e.value, "x:%s", name);
            change(OP_RENAME_BUTTON);
        }
    } else {
        bool fresh = e.fresh;
        e.fresh = false;   // teach.c's now
        go(OFF);
        teach_button(e.remote, fresh, e.index, name, e.from_menu);
    }
}

// Out of Add button, to where it was opened from.
static void leave_add(void)
{
    if (e.state != NAME_REMOTE && e.fresh && e.remote->kind == OTHER) edit_new_remote(e.remote);
    else if (e.fresh) {
        State from = e.state;
        free(e.remote);
        e.fresh = false;
        go(OFF);
        if (from == NAME_REMOTE) teach_add();
        else screen_home();
    } else if (e.from_menu) {
        go(MENU);
    } else {
        go(OFF);
        screen_named(e.index, NULL);
    }
}

// One step back from a name.
static void cancel(void)
{
    if (e.state == RENAME_REMOTE) go(MENU);
    else if (e.state == RENAME_BUTTON) go(ONE);
    else if (e.state == NAME_BUTTON && pick_any(e.remote)) {
        e.row = -1;
        go(ADD_HOW);
    } else leave_add();
}

static void typed(Typing t)
{
    if (t == TYPING_DONE) named_ok();
    else if (t == TYPING_CANCEL) cancel();
}

// ---- input ----

static bool typing(void) { return e.state >= NAME_BUTTON && e.state <= RENAME_BUTTON; }
static bool listed(void) { return e.state == MENU || e.state == NAMED || e.state == PICK || e.state == KEY_PICK; }
static int listing(int out[BUTTONS_MAX]);

#define USUAL BUTTONS_MAX   // the chooser's first tile: what the key does without a choice

// The button e.key has as the chooser counts them: its place in listing() from 1, or 0 for the usual.
static int choice_of(void)
{
    int order[BUTTONS_MAX], n = listing(order);
    for (int i = 0; i < n; i++)
        if (is(e.remote->buttons[order[i]].id, e.remote->keys[e.key])) return i + 1;
    return 0;
}

static void choose_for(Key key)
{
    e.key = key;
    e.list_y = 0;
    e.state = KEY_PICK;   // the listing is this state's
    e.cell = choice_of();
    screen_changed();
}

static void take_choice(const char *id)
{
    if (is(id, e.remote->keys[e.key])) go(KEYS);
    else {
        snprintf(e.value, sizeof e.value, "%s", id);
        change(OP_KEY);
    }
}

// Asks before deleting the button e.id names, or the remote when it is empty; or before unlinking its tags.
static void ask(bool unlink)
{
    e.unlink = unlink;
    e.from = e.state;
    e.choice = 0;   // Cancel
    go(CONFIRM);
}

// Leaves a question or a failure for the screen it came from.
static void give_up(void)
{
    if (e.state == FAILED && e.offered) leave_offer();
    else if (e.state == CONFIRM || e.op == OP_DELETE_BUTTON) go(e.from);
    else if (e.op == OP_COPY) go(COPY);
    else if (e.op == OP_MIX) go(TICK);
    else if (e.op == OP_MOVE) go(NAMED);
    else if (e.op == OP_KEY) go(KEY_PICK);
    else if (e.op == OP_RENAME_BUTTON) go(ONE);
    else go(MENU);
}

// What the chooser says to a tap or a key, while one of its screens is up.
static void picked(Pick result)
{
    if (e.state == COPY) {
        if (result == PICK_CANCEL) {
            e.row = -1;
            go(ADD_HOW);
        } else if (result == PICK_DONE) {
            e.source = pick_chosen(0, &e.source_at);
            change(OP_COPY);
        }
    } else if (result == PICK_CANCEL) {   // the ticks go, and the name is there to change
        typing_start("Remote name", e.remote->name);
        go(NAME_REMOTE);
    } else if (result == PICK_DONE) change(OP_MIX);
}

// Where the moved button was put down.
static void move_to(int place)
{
    e.place = place;
    if (place_of(e.remote) != place) change(OP_MOVE);
    else show_moved();
}

static void menu_tap(int what)
{
    e.row = what == e.row ? e.row : -1;
    switch (what) {
    case E_BACK:
        go(OFF);
        screen_open(e.index);
        break;
    case R_TEACH:
        go(OFF);
        teach_learn(e.remote, e.index);
        break;
    case R_ADD: edit_add_button(e.remote, false, e.index, true, ""); break;
    case R_NAMED:
    case R_PICK:
        e.cell = e.list_y = 0;
        go(what == R_NAMED ? NAMED : PICK);
        break;
    case R_RENAME:
        typing_start("Remote name", e.remote->name);
        go(RENAME_REMOTE);
        break;
    case R_KEYS: go(KEYS); break;
    case R_SENDS: change(OP_SENDS); break;
    case R_FLIP: change(OP_FLIP); break;
    case R_RESTORE: change(OP_RESTORE); break;
    case R_LINK: go(TAG_WAIT); break;
    case R_UNLINK:
    case R_DELETE:
        *e.id = 0;
        ask(what == R_UNLINK);
        break;
    default: break;
    }
}

void edit_tap(int what)
{
    if (listed()) *(e.state == MENU ? &e.menu_y : &e.list_y) = lv_obj_get_scroll_y(e.column);
    if (e.state == TAG_OFFER) e.ask_y = lv_obj_get_scroll_y(e.column);
    if (typing()) typed(typing_tap(what));
    else if (e.state == COPY || e.state == TICK) picked(pick_tap(what));
    else if (e.state == ADD_HOW) {
        if (what == E_BACK) leave_add();
        else if (what == E_OLD) {
            typing_start("Button name", "");
            go(NAME_BUTTON);
        } else {
            pick_start(e.remote, false);
            go(COPY);
        }
    } else if (e.state == MOVE) {
        if (what == E_BACK) go(ONE);
        else move_to(what == B_FIRST + BUTTONS_MAX ? e.place : what - B_FIRST);
    } else if (e.state == MENU) menu_tap(what);
    else if (e.state == KEYS) {
        if (what == E_BACK) go(MENU);
        else choose_for((Key)(what - B_FIRST));
    } else if (e.state == KEY_PICK) {
        if (what == E_BACK) go(KEYS);
        else take_choice(what == B_FIRST + USUAL ? "" : e.remote->buttons[what - B_FIRST].id);
    } else if (e.state == NAMED || e.state == PICK) {
        if (what == E_BACK) go(MENU);
        else if (e.state == PICK) {
            e.cell = 0;
            for (int i = 0; i < e.remote->count; i++)
                if (i == what - B_FIRST) {
                    snprintf(e.id, sizeof e.id, "%s", e.remote->buttons[i].id);
                    ask(false);
                }
        } else edit_button(e.remote, e.index, e.remote->buttons[what - B_FIRST].id);
    } else if (e.state == ONE) {
        if (what == E_BACK) list_or_menu(NAMED);
        else if (what == E_AGAIN) {
            go(OFF);
            teach_button(e.remote, false, e.index, e.id + 2, true);
        } else if (what == E_RENAME) {
            typing_start("Button name", e.id + 2);
            go(RENAME_BUTTON);
        } else if (what == E_REMOVE) ask(false);
        else if (what == E_MOVE) {
            e.place = place_of(e.remote);
            e.list_y = 0;
            go(MOVE);
        }
    } else if (e.state == CONFIRM) {
        if (what == E_DELETE) change(e.unlink ? OP_UNLINK : *e.id ? OP_DELETE_BUTTON : OP_DELETE);
        else give_up();
    } else if (e.state == FAILED) {
        if (what == E_RETRY) change(e.op);
        else give_up();
    } else if (e.state == RESULT) {
        if (e.op == OP_DELETE) {
            go(OFF);
            screen_home();
        } else if (e.op == OP_LINK && e.offered) {
            if (!e.linked) leave_offer();
            else {
                e.offered = false;
                go(OFF);
                screen_open(e.index);
            }
        } else go(MENU);
    } else if (e.state == TAG_WAIT) {
        if (what == E_BACK) go(MENU);
    } else if (e.state == TAG_OFFER) {
        if (what == E_SKIP) leave_offer();
        else {
            e.index = what - B_FIRST;
            e.remote = screen_library()->items[e.index];
            link_tag();
        }
    } else if (e.state == FULL) {
        if (e.from_menu) go(MENU);
        else {
            go(OFF);
            screen_named(e.index, NULL);
        }
    }
}

// ---- the D-pad ----

// A remote with no layout has no buttons to walk through, and one with nothing learned none to delete.
static bool shown(int row)
{
    if (row == R_TEACH) return LAYOUTS[e.remote->kind].count > 0;
    if (row == R_NAMED) return named(e.remote) > 0;
    if (row == R_FLIP) return remote_button(e.remote, "mute") != NULL;
    if (row == R_LINK) return REMOTE_DOT_NFC && tags_readable();
    if (row == R_UNLINK) {
        for (int i = 0; REMOTE_DOT_NFC && i < TAGS_MAX; i++)
            if (*e.remote->tags[i]) return true;
        return false;
    }
    return (row != R_PICK && row != R_KEYS) || e.remote->count > 0;
}

// Edit and a button's screen: up and down move, blue acts. Nothing is selected to begin with.
static void rows_key(Key key)
{
    static const int ACTIONS[] = {E_AGAIN, E_RENAME, E_REMOVE};
    bool menu = e.state == MENU;
    int first = 0, last = menu ? R_DELETE : 2;
    while (menu && !shown(first)) first++;
    if (key == K_BACK) edit_tap(E_BACK);
    else if (key == K_ACTION && e.row >= 0) edit_tap(menu ? e.row : ACTIONS[e.row]);
    else if (key == K_UP || key == K_DOWN || key == K_ACTION) {
        if (e.row < 0) e.row = first;
        else {
            int step = key == K_UP ? -1 : 1, row = e.row + step;
            while (menu && row >= first && row <= last && !shown(row)) row += step;
            if (row >= first && row <= last) e.row = row;
        }
        screen_changed();
    }
}

// The buttons of a list, in the order shown: the layout's in its own order, then the named ones.
static int listing(int out[BUTTONS_MAX])
{
    const Layout *layout = &LAYOUTS[e.remote->kind];
    int n = 0;
    for (int i = 0; e.state != NAMED && i < layout->count; i++) {
        int at = remote_index(e.remote, layout->slots[i].id);
        if (at >= 0) out[n++] = at;
    }
    for (int i = 0; i < e.remote->count; i++)
        if (is_named(e.remote->buttons[i].id)) out[n++] = i;
    return n;
}

// Two to a row, as on the page of named buttons.
static void list_key(Key key)
{
    int order[BUTTONS_MAX], n = listing(order);
    if (key == K_BACK) edit_tap(E_BACK);
    else if (key == K_ACTION) {
        int cell = e.cell;
        edit_tap(B_FIRST + order[cell]);
        if (e.state == CONFIRM) e.cell = cell;
    } else {
        int next = e.cell + (key == K_LEFT ? -1 : key == K_RIGHT ? 1 : key == K_UP ? -2 : 2);
        if (next >= 0 && next < n) {
            e.cell = next;
            screen_changed();
        }
    }
}

// Usual and then the buttons, two to a row.
static void choice_key(Key key)
{
    int order[BUTTONS_MAX], n = listing(order) + 1;
    if (key == K_BACK) edit_tap(E_BACK);
    else if (key == K_ACTION) edit_tap(B_FIRST + (e.cell ? order[e.cell - 1] : USUAL));
    else {
        int next = e.cell + (key == K_LEFT ? -1 : key == K_RIGHT ? 1 : key == K_UP ? -2 : 2);
        if (next >= 0 && next < n) {
            e.cell = next;
            screen_changed();
        }
    }
}

// The remotes two to a row, and Not now below them.
static void offer_key(Key key)
{
    int n = screen_library()->count, at = e.ask_cell;
    if (key == K_BACK) edit_tap(E_SKIP);
    else if (key == K_ACTION) edit_tap(at < n ? B_FIRST + at : E_SKIP);
    else {
        if (at == n) {
            if (key == K_UP) at = e.ask_from;
        } else if (key == K_LEFT && at % 2) at--;
        else if (key == K_RIGHT && at % 2 == 0 && at + 1 < n) at++;
        else if (key == K_UP && at >= 2) at -= 2;
        else if (key == K_DOWN) {
            if (at + 2 < n) at += 2;
            else if (at / 2 < (n - 1) / 2) at = n - 1;
            else e.ask_from = at, at = n;
        }
        if (at != e.ask_cell) {
            e.ask_cell = at;
            screen_changed();
        }
    }
}

// Whether there is something else among the named ones to change places with.
static bool movable(void)
{
    int unit[BUTTONS_MAX];
    return named_units(e.remote, unit) > 1;
}

// A button's screen with all four: two by two, as they look.
static void quarters_key(Key key)
{
    static const int ACTIONS[] = {E_AGAIN, E_RENAME, E_MOVE, E_REMOVE};
    if (key == K_BACK) {
        edit_tap(E_BACK);
        return;
    }
    if (key == K_ACTION && e.row >= 0) {
        edit_tap(ACTIONS[e.row]);
        return;
    }
    if (e.row < 0) e.row = 0;
    else if (key == K_LEFT || key == K_RIGHT) e.row = (e.row & ~1) | (key == K_RIGHT);
    else e.row = (e.row & 1) | (key == K_DOWN ? 2 : 0);
    screen_changed();
}

// The arrows carry the button, blue puts it down, red leaves it where it was.
static void move_key(Key key)
{
    if (key == K_BACK) edit_tap(E_BACK);
    else if (key == K_ACTION) move_to(e.place);
    else {
        int next = e.place + (key == K_LEFT ? -1 : key == K_RIGHT ? 1 : key == K_UP ? -2 : 2);
        int unit[BUTTONS_MAX];
        if (next >= 0 && next < named_units(e.remote, unit)) {
            e.place = next;
            screen_changed();
        }
    }
}

// How to add: two side by side.
static void how_key(Key key)
{
    if (key == K_BACK) edit_tap(E_BACK);
    else if (key == K_ACTION && e.row >= 0) edit_tap(e.row ? E_OTHER : E_OLD);
    else {
        e.row = key == K_RIGHT;
        screen_changed();
    }
}

void edit_key(Key key)
{
    if (e.state == BUSY) return;
    feel(FEEL_PRESS);
    if (typing()) typed(typing_key(key));
    else if (e.state == COPY || e.state == TICK) picked(pick_key(key));
    else if (e.state == ADD_HOW) how_key(key);
    else if (e.state == MOVE) move_key(key);
    else if (e.state == KEYS) edit_tap(B_FIRST + key);   // a press on the Dot picks its tile, red too
    else if (e.state == KEY_PICK) choice_key(key);
    else if (e.state == ONE && movable()) quarters_key(key);
    else if (e.state == MENU || e.state == ONE) rows_key(key);
    else if (e.state == NAMED || e.state == PICK) list_key(key);
    else if (e.state == CONFIRM) {
        if (key == K_BACK) give_up();
        else if (key == K_ACTION) edit_tap(e.choice ? E_DELETE : E_CANCEL);
        else {
            e.choice = key == K_RIGHT || key == K_DOWN;
            screen_changed();
        }
    } else if (e.state == TAG_OFFER) offer_key(key);
    else if (e.state == TAG_WAIT) {
        if (key == K_BACK) edit_tap(E_BACK);
    } else if (key == K_BACK) edit_tap(e.state == FAILED ? E_BACK : E_OK);
    else if (key == K_ACTION) edit_tap(e.state == FAILED ? E_RETRY : E_OK);
}

void edit_tick(void)
{
    if (e.state == TAG_WAIT && tags_readable() != e.reader) screen_changed();
    if (typing()) typing_tick();
    else run();
}

// ---- screens ----

static void title(const char *s)
{
    // a long name goes in the smaller face, and on two lines when one is too short for it
    const lv_font_t *font = &kui_font_name;
    lv_point_t size;
    lv_text_get_size(&size, s, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    if (size.x > TITLE_W) font = &kui_font_button;
    lv_text_get_size(&size, s, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    bool two = size.x > TITLE_W;
    lv_obj_t *o;
    int height = name_text(lv_screen_active(), s, font, two ? TWO_LINES_W : TITLE_W, two ? 2 : 1, &o);
    lv_obj_set_style_text_color(o, lv_color_hex(skin->text), 0);
    lv_obj_set_pos(o, TITLE_X, ARROW_Y - height / 2);
}

// A wide key that says what it does, in Edit and on a button's screen.
static lv_obj_t *row(lv_obj_t *column, int what, const char *word, int y, int h, bool chosen)
{
    Look look = what == R_DELETE || what == E_REMOVE ? LOOK_SECOND : LOOK_KEY;
    lv_obj_t *o = column ? screen_item(column, what, look, 0, y, ROW_W, h)
                         : screen_button(what, look, ROW_X, y, ROW_W, h);
    focusable(o);
    lv_obj_set_state(o, LV_STATE_CHECKED, chosen);
    if (word) put_word(o, word, &kui_font_name);
    return o;
}

// A row that says how something is set, with what that means under it.
static void setting(lv_obj_t *o, const char *says, const char *means)
{
    lv_obj_align(text(o, says, &kui_font_button, LV_SIZE_CONTENT), LV_ALIGN_CENTER, 0, -16);
    lv_obj_t *hint = text(o, means, &kui_font_button, LV_SIZE_CONTENT);
    lv_obj_set_style_text_color(hint, lv_color_hex(skin->muted), 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(skin->bg), LV_STATE_PRESSED);
    lv_obj_align(hint, LV_ALIGN_CENTER, 0, 18);
}

static void scroll(lv_obj_t *column, int y, lv_obj_t *chosen)
{
    lv_obj_update_layout(column);
    lv_obj_scroll_to_y(column, y, LV_ANIM_OFF);
    if (chosen) lv_obj_scroll_to_view(chosen, LV_ANIM_OFF);
}

static void menu_screen(void)
{
    static const char *const WORDS[ROWS] = {
        [R_TEACH] = "Teach buttons",    [R_ADD] = "Add button",     [R_NAMED] = "Named buttons",
        [R_KEYS] = "D-pad and buttons",
        [R_RENAME] = "Rename remote",   [R_PICK] = "Delete a button", [R_RESTORE] = "Restore from SD",
        [R_LINK] = "Link a tag",        [R_UNLINK] = "Unlink tags", [R_DELETE] = "Delete remote",
    };
    char name[LABEL_MAX + 8];
    snprintf(name, sizeof name, "Edit %s", e.remote->name);
    lv_point_t size;
    lv_text_get_size(&size, name, &kui_font_name, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    title(size.x > TITLE_W ? "Edit" : name);
    e.column = screen_list(ROW_X, ROW_W);
    lv_obj_t *chosen = NULL;
    int y = 0;
    for (int i = 0; i < ROWS; i++) {
        if (!shown(i)) continue;
        if (i == R_DELETE) y += 24;   // apart from the rest
        lv_obj_t *o = row(e.column, i, WORDS[i], y, ROW_H, i == e.row);
        y += ROW_H + 8;
        if (i == e.row) chosen = o;
        if (i == R_SENDS)
            setting(o, e.remote->sends > 1 ? "Send each press: 3 times" : "Send each press: once",
                    "3 times if presses are missed");
        if (i == R_FLIP)
            setting(o, e.remote->flip_mute ? "Mute when face down: on" : "Mute when face down: off",
                    "Turned back, it unmutes");
    }
    scroll(e.column, e.menu_y, chosen);
}

static void list_screen(void)
{
    title(e.state == NAMED ? "Named buttons" : "Delete a button");
    int order[BUTTONS_MAX], n = listing(order);
    if (e.cell >= n) e.cell = n - 1;
    e.column = screen_list(42, 2 * TILE_W + 8);
    lv_obj_t *chosen = NULL;
    for (int i = 0; i < n; i++) {
        lv_obj_t *o = screen_item(e.column, B_FIRST + order[i], LOOK_KEY, i % 2 * (TILE_W + 8), i / 2 * (TILE_H + 8),
                                  TILE_W, TILE_H);
        choosable(o);
        const char *id = e.remote->buttons[order[i]].id;
        named_face(o, label_of(e.remote, id), TILE_W);
        if (i != e.cell) continue;
        lv_obj_set_state(o, LV_STATE_CHECKED, true);
        chosen = o;
    }
    scroll(e.column, e.list_y, chosen);
}

static void confirm_screen(void)
{
    static const struct { int what; const char *word; int x; } CHOICES[] = {{E_CANCEL, "Cancel", 63},
                                                                            {E_DELETE, "Delete", 255}};
    for (int i = 0; i < 2; i++) {
        lv_obj_t *o = screen_button(CHOICES[i].what, i ? LOOK_SECOND : LOOK_KEY, CHOICES[i].x, 236, 184, 120);
        choosable(o);
        lv_obj_set_state(o, LV_STATE_CHECKED, i == e.choice);
        put_word(o, i && e.unlink ? "Unlink" : CHOICES[i].word, &kui_font_name);
    }
    title(e.unlink ? "Unlink tags" : *e.id ? "Delete button" : "Delete remote");
    char question[96];
    if (e.unlink) snprintf(question, sizeof question, "Unlink all tags from %s?", e.remote->name);
    else if (*e.id) snprintf(question, sizeof question, "Delete %s?", label_of(e.remote, e.id));
    else snprintf(question, sizeof question, "Delete %s and its SD backup?", e.remote->name);
    headline(question);
}

static void waiting_screen(void)
{
    title("Link a tag");
    lv_obj_t *picture = icon_on(lv_screen_active(), icon(ICON_TAG_LARGE));
    lv_obj_align(picture, LV_ALIGN_TOP_MID, 0, 96);
    e.reader = tags_readable();
    words(e.reader ? "Hold a tag to the\nupper back of the Dot." : "The tag reader\ndoes not answer.", &kui_font_name,
          skin->text, SCREEN_W / 2, 262, 400);
}

static void offer_screen(void)
{
    const Library *lib = screen_library();
    screen_arrow(E_SKIP);
    words("New tag. Link it\nto a remote?", &kui_font_button, skin->text, 278, ARROW_Y, 220);
    e.column = screen_list(ROW_X, 2 * ASK_W + 8);
    lv_obj_set_height(e.column, SKIP_Y - 8 - (BAR_H + 8));
    lv_obj_t *chosen = NULL;
    for (int i = 0; i < lib->count; i++) {
        const Remote *r = lib->items[i];
        bool tall = lib->count <= 2;   // or the names need the room
        int high = tall ? ASK_TALL : ASK_H;
        lv_obj_t *o = screen_item(e.column, B_FIRST + i, LOOK_KEY, i % 2 * (ASK_W + 8), i / 2 * (high + 8),
                                  ASK_W, high);
        choosable(o);
        lv_obj_t *name;
        name_text(o, r->name, tall ? &kui_font_name : &kui_font_button, ASK_W - 24, 2, &name);
        lv_obj_center(name);
        if (i != e.ask_cell) continue;
        lv_obj_set_state(o, LV_STATE_CHECKED, true);
        chosen = o;
    }
    lv_obj_t *skip = screen_button(E_SKIP, LOOK_SECOND, 126, SKIP_Y, 250, 92);
    choosable(skip);
    lv_obj_set_state(skip, LV_STATE_CHECKED, e.ask_cell >= lib->count);
    put_word(skip, "Not now", &kui_font_name);
    scroll(e.column, e.ask_y, chosen);
}

static void one_screen(void)
{
    static const struct { int what; const char *word; } WHAT[] = {
        {E_AGAIN, "Teach again"}, {E_RENAME, "Rename"}, {E_MOVE, "Move"}, {E_REMOVE, "Delete"}};
    title(label_of(e.remote, e.id));
    if (!movable()) {
        row(NULL, E_AGAIN, "Teach again", 76, 96, e.row == 0);
        row(NULL, E_RENAME, "Rename", 180, 96, e.row == 1);
        row(NULL, E_REMOVE, "Delete", 284, 96, e.row == 2);
        return;
    }
    for (int i = 0; i < 4; i++) {
        lv_obj_t *o = screen_button(WHAT[i].what, i == 3 ? LOOK_SECOND : LOOK_KEY, ROW_X + i % 2 * 194,
                                    76 + i / 2 * 152, 186, 144);
        focusable(o);
        lv_obj_set_state(o, LV_STATE_CHECKED, i == e.row);
        put_word(o, WHAT[i].word, &kui_font_name);
    }
}

static void how_screen(void)
{
    static const struct { int what; const char *word; } WHAT[] = {
        {E_OLD, "From your\nold remote"}, {E_OTHER, "From another\nremote"}};
    title("Add button");
    for (int i = 0; i < 2; i++) {
        lv_obj_t *o = screen_button(WHAT[i].what, LOOK_KEY, ROW_X + i * 194, 112, 186, 232);
        focusable(o);
        lv_obj_set_state(o, LV_STATE_CHECKED, i == e.row);
        put_word(o, WHAT[i].word, &kui_font_button);
    }
}

// The named buttons as they would be, the one being moved lit.
static void move_screen(void)
{
    title("Tap its new place");
    int order[BUTTONS_MAX], unit[BUTTONS_MAX], units = named_units(e.remote, unit), n = 0;
    int moved = unit[place_of(e.remote)];
    for (int u = 0; u < units; u++)
        if (unit[u] != moved) order[n++] = unit[u];
    memmove(&order[e.place + 1], &order[e.place], (size_t)(n - e.place) * sizeof order[0]);
    order[e.place] = moved;
    e.column = screen_list(42, 2 * TILE_W + 8);
    lv_obj_t *lit = NULL;
    for (int i = 0; i <= n; i++) {
        bool it = order[i] == moved;
        // a tile sends its place; the moved one, itself
        lv_obj_t *o = screen_item(e.column, B_FIRST + (it ? BUTTONS_MAX : i), it ? LOOK_ACTION : LOOK_KEY,
                                  i % 2 * (TILE_W + 8), i / 2 * (TILE_H + 8), TILE_W, TILE_H);
        bool up;
        char both[LABEL_MAX + 4];
        if (button_pair(e.remote, order[i], &up) < 0) named_face(o, e.remote->buttons[order[i]].id + 2, TILE_W);
        else {
            pair_label(e.remote, order[i], both);
            named_face(o, both, TILE_W);
        }
        if (it) lit = o;
    }
    // the list stays where the finger or the last move left it, as far as the lit one allows
    scroll(e.column, e.list_y, lit);
    e.list_y = lv_obj_get_scroll_y(e.column);
}

#define ARM_W   92    // a tile of the D-pad's cross, which is as the D-pad lies
#define ARM_H  104
#define ARM_X   40
#define MARK_X 340    // blue and red, above it on the Dot and beside it here
#define MARK_W 110

// The six as the Dot has them, each with what it sends.
static void keys_screen(void)
{
    static const struct { int x, y, w, h; } AT[K_NONE] = {
        [K_UP] = {ARM_X + ARM_W + 8, 68, ARM_W, ARM_H},
        [K_DOWN] = {ARM_X + ARM_W + 8, 68 + 2 * (ARM_H + 8), ARM_W, ARM_H},
        [K_LEFT] = {ARM_X, 68 + ARM_H + 8, ARM_W, ARM_H},
        [K_RIGHT] = {ARM_X + 2 * (ARM_W + 8), 68 + ARM_H + 8, ARM_W, ARM_H},
        [K_ACTION] = {MARK_X, 80, MARK_W, 144}, [K_BACK] = {MARK_X, 232, MARK_W, 144}};
    title("D-pad and buttons");
    for (int k = 0; k < K_NONE; k++) {
        const char *id = e.remote->keys[k];
        Look look = k == K_ACTION ? LOOK_BLUE : k == K_BACK ? LOOK_RED : *id ? LOOK_KEY : LOOK_QUIET;
        lv_obj_t *o = screen_button(B_FIRST + k, look, AT[k].x, AT[k].y, AT[k].w, AT[k].h);
        const char *says = *id ? label_of(e.remote, id) : "Usual";
        bool arrow = k < K_ACTION;
        lv_obj_t *name;
        int h = name_text(o, says, &kui_font_button, AT[k].w - 8, arrow ? 2 : 4, &name);
        if (!arrow) lv_obj_center(name);
        else {
            int from = (AT[k].h - 32 - 4 - h) / 2;
            lv_obj_align(icon_on(o, icon((Icon)(ICON_UP + k))), LV_ALIGN_TOP_MID, 0, from);
            lv_obj_align(name, LV_ALIGN_TOP_MID, 0, from + 36);
        }
    }
}

// Words only: Usual first, then every button. The one the key has is filled, the D-pad's choice blue.
static void choice_screen(void)
{
    static const char *const TITLES[K_NONE] = {"Up sends", "Down sends", "Left sends",
                                               "Right sends", "Blue sends", "Red sends"};
    title(TITLES[e.key]);
    int order[BUTTONS_MAX], n = listing(order) + 1, has = choice_of();
    if (e.cell >= n) e.cell = n - 1;
    e.column = screen_list(42, 2 * TILE_W + 8);
    lv_obj_t *chosen = NULL;
    for (int i = 0; i < n; i++) {
        lv_obj_t *o = screen_item(e.column, B_FIRST + (i ? order[i - 1] : USUAL), i == has ? LOOK_SOLID : LOOK_KEY,
                                  i % 2 * (TILE_W + 8), i / 2 * (TILE_H + 8), TILE_W, TILE_H);
        choosable(o);
        named_face(o, i ? label_of(e.remote, e.remote->buttons[order[i - 1]].id) : "Usual", TILE_W);
        if (i != e.cell) continue;
        lv_obj_set_state(o, LV_STATE_CHECKED, true);
        chosen = o;
    }
    scroll(e.column, e.list_y, chosen);
}

void edit_build(void)
{
    e.column = NULL;
    if (typing()) {
        typing_build();
        return;
    }
    if (e.state == BUSY) {
        words(e.pending ? "One moment..." : e.op == OP_DELETE ? "Deleting..." : "Saving...", &kui_font_name, skin->muted,
              251, 205, 340);
        return;
    }
    if (e.state == RESULT) {   // OK is the way on
        // no arrow here, so the title is in the middle
        words(e.op == OP_DELETE ? "Delete remote" : e.op == OP_LINK ? "Link a tag" : "Restore from SD",
              &kui_font_name, skin->text, SCREEN_W / 2, ARROW_Y, 270);
        headline(e.result);
        if (e.note) words(e.note, &kui_font_button, skin->accent, 251, 200, 320);
        put_word(screen_button(E_OK, LOOK_BLUE, 101, 246, 300, 110), "OK", &kui_font_name);
        return;
    }
    if (e.state == TAG_OFFER) {
        offer_screen();
        return;
    }
    if (e.state == COPY || e.state == TICK) {
        pick_build();
        return;
    }
    screen_arrow(e.state == FULL ? E_OK : E_BACK);
    if (e.state == MENU) menu_screen();
    else if (e.state == NAMED || e.state == PICK) list_screen();
    else if (e.state == ONE) one_screen();
    else if (e.state == ADD_HOW) how_screen();
    else if (e.state == MOVE) move_screen();
    else if (e.state == KEYS) keys_screen();
    else if (e.state == KEY_PICK) choice_screen();
    else if (e.state == CONFIRM) confirm_screen();
    else if (e.state == TAG_WAIT) waiting_screen();
    else if (e.state == FAILED) {
        headline(e.op == OP_DELETE ? "Could not delete" : "Could not save");
        put_word(screen_button(E_RETRY, LOOK_BLUE, 101, 236, 300, 120), "Try again", &kui_font_name);
    } else {   // FULL
        title("Add button");
        headline("No room for more buttons");
        put_word(screen_button(E_OK, LOOK_BLUE, 101, 230, 300, 110), "OK", &kui_font_name);
    }
}
