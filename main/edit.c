// SPDX-License-Identifier: GPL-3.0-or-later
#include "edit.h"
#include "faces.h"
#include "teach.h"
#include "typing.h"
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

#define TITLE_X 164   // the bar, right of the arrow's target
#define TITLE_W 260

enum { E_TEACH, E_ADD, E_BACK, E_OK };   // the first two: the rows of Edit, from the top

typedef enum { OFF, MENU, FULL, NAME_BUTTON, NAME_REMOTE } State;

static struct {
    State state;
    Remote *remote;
    bool fresh, from_menu;
    int index;
    int row;   // the D-pad's row of Edit, or -1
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

void edit_open(Remote *r, int index)
{
    e.remote = r;
    e.index = index;
    e.fresh = false;
    e.row = -1;
    go(MENU);
}

static int named(const Remote *r)
{
    int n = 0;
    for (int i = 0; i < r->count; i++) n += !strncmp(r->buttons[i].id, "x:", 2);
    return n;
}

void edit_add_button(Remote *r, bool fresh, int index, bool from_menu, const char *name)
{
    e.remote = r;
    e.fresh = fresh;
    e.index = index;
    e.from_menu = from_menu;
    // room for every slot of the kind stays free, so that teaching the layout never runs out
    if (named(r) >= BUTTONS_MAX - LAYOUTS[r->kind].count) go(FULL);
    else {
        typing_start("Button name", name);
        go(NAME_BUTTON);
    }
}

void edit_new_remote(Remote *r)
{
    e.remote = r;
    e.fresh = true;
    typing_start("Remote name", r->name);
    go(NAME_REMOTE);
}

// ---- names ----

static bool button_name_used(const Remote *r, const char *name)
{
    for (int i = 0; i < r->count; i++) {
        const char *id = r->buttons[i].id;
        if (!strncmp(id, "x:", 2) && !strcasecmp(id + 2, name)) return true;
    }
    const Layout *layout = &LAYOUTS[r->kind];
    for (int i = 0; i < layout->count; i++)
        if (!strcasecmp(layout->slots[i].label, name) && remote_button((Remote *)r, layout->slots[i].id)) return true;
    return false;
}

static bool remote_name_used(const char *name)
{
    const Library *lib = screen_library();
    for (int i = 0; i < lib->count; i++)
        if (lib->items[i] != e.remote && !strcasecmp(lib->items[i]->name, name)) return true;
    return false;
}

static void named_ok(void)
{
    const char *name = typing_text();
    if (!*name) {
        typing_error("Enter a name");
    } else if (e.state == NAME_REMOTE ? remote_name_used(name) : button_name_used(e.remote, name)) {
        typing_error("That name is used");
    } else if (e.state == NAME_REMOTE) {
        snprintf(e.remote->name, sizeof e.remote->name, "%s", name);
        edit_add_button(e.remote, true, 0, false, "");
    } else {
        bool fresh = e.fresh;
        e.fresh = false;   // teach.c's now
        go(OFF);
        teach_button(e.remote, fresh, e.index, name, e.from_menu);
    }
}

// One step back from a name.
static void cancel(void)
{
    if (e.state == NAME_BUTTON && e.fresh && e.remote->kind == OTHER) {
        edit_new_remote(e.remote);
        return;
    }
    State from = e.state;
    if (e.fresh) {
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

static void typed(Typing t)
{
    if (t == TYPING_DONE) named_ok();
    else if (t == TYPING_CANCEL) cancel();
}

// ---- input ----

static bool typing(void) { return e.state == NAME_BUTTON || e.state == NAME_REMOTE; }

void edit_tap(int what)
{
    if (typing()) typed(typing_tap(what));
    else if (e.state == FULL) {
        if (e.from_menu) go(MENU);
        else {
            go(OFF);
            screen_named(e.index, NULL);
        }
    } else if (what == E_BACK) {
        go(OFF);
        screen_open(e.index);
    } else if (what == E_ADD) {
        edit_add_button(e.remote, false, e.index, true, "");
    } else if (what == E_TEACH) {
        go(OFF);
        teach_learn(e.remote, e.index);
    }
}

// A remote with no layout has no buttons to walk through.
static int first_row(void) { return LAYOUTS[e.remote->kind].count ? E_TEACH : E_ADD; }

static void menu_key(Key key)
{
    if (key == K_BACK) edit_tap(E_BACK);
    else if (key == K_ACTION && e.row >= 0) edit_tap(e.row);
    else if (key == K_UP || key == K_DOWN || key == K_ACTION) {
        e.row = e.row < 0 || key == K_UP ? first_row() : E_ADD;
        screen_changed();
    }
}

void edit_key(Key key)
{
    if (typing()) {
        feel(FEEL_PRESS);
        typed(typing_key(key));
    } else if (e.state == MENU) {
        feel(FEEL_PRESS);
        menu_key(key);
    } else if (key == K_ACTION || key == K_BACK) {
        feel(FEEL_PRESS);
        edit_tap(E_OK);
    }
}

void edit_tick(void)
{
    if (typing()) typing_tick();
}

// ---- screens ----

static void title(const char *s)
{
    lv_obj_t *o;
    int height = name_text(lv_screen_active(), s, &kui_font_name, TITLE_W, 1, &o);
    lv_obj_set_style_text_color(o, lv_color_hex(TEXT), 0);
    lv_obj_set_pos(o, TITLE_X, ARROW_Y - height / 2);
}

static void row(int what, const char *icon, const char *word, int y, int h)
{
    lv_obj_t *o = screen_button(what, LOOK_KEY, 81, y, 340, h);
    focusable(o);
    lv_obj_set_state(o, LV_STATE_CHECKED, what == e.row);
    lv_obj_align(text(o, icon, &lv_font_montserrat_32, 40), LV_ALIGN_LEFT_MID, 48, 0);
    lv_obj_align(text(o, word, &kui_font_name, LV_SIZE_CONTENT), LV_ALIGN_LEFT_MID, 108, 0);
}

void edit_build(void)
{
    if (typing()) {
        typing_build();
        return;
    }
    screen_arrow(e.state == FULL ? E_OK : E_BACK);
    if (e.state == FULL) {
        title("Add button");
        words("No room for more buttons", &kui_font_name, TEXT, 251, 160, 420);
        put_word(screen_button(E_OK, LOOK_BLUE, 101, 230, 300, 110), "OK", &kui_font_name);
        return;
    }
    char name[LABEL_MAX + 8];
    snprintf(name, sizeof name, "Edit %s", e.remote->name);
    title(name);
    bool teach = first_row() == E_TEACH;
    if (teach) row(E_TEACH, LV_SYMBOL_EDIT, "Teach buttons", 96, 128);
    row(E_ADD, LV_SYMBOL_PLUS, "Add button", teach ? 240 : 168, 128);
}
