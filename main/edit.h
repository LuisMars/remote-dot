// SPDX-License-Identifier: GPL-3.0-or-later
// The Edit screen, and the names typed for buttons and remotes. ui.c lends the screen, as to teach.c.
#pragma once

#include "app.h"

void edit_reset(void);
bool edit_on(void);
void edit_open(Remote *r, int index);   // the Edit screen of the library's remote at index
void edit_button(Remote *r, int index, const char *id);   // and the screen of one of its named buttons
// Asks for a button's name, then teaches it. fresh: r is new, not in the library, and ours to free.
// from_menu: going back leads to the Edit screen.
void edit_add_button(Remote *r, bool fresh, int index, bool from_menu, const char *name);
void edit_new_remote(Remote *r);        // a new remote, ours to free: its name, then its first button's
void edit_new_mix(Remote *r);           // the same, then buttons of the other remotes are ticked

// NFC tags. What a tag may do over the screen shown: act now (Edit's menu, Link a tag), wait until the
// screen is left (a change, its result, the lists), or be forgotten (typing and questions). Link a tag
// waits for one, and about one that nobody knows the question which remote it is for is asked.
typedef enum { MOOD_ACTS, MOOD_LATER, MOOD_NEVER } Mood;
Mood edit_mood(void);
bool edit_awaits_tag(void);
void edit_tag(const char *tag);          // while edit_awaits_tag()
bool edit_offer_tag(const char *tag);    // false when it is being asked about another

// What to say of a restore that did not work, here and on Home; NULL when nothing stopped it.
const char *edit_restore_trouble(const StoreResult *store, bool added);

void edit_answer(const Answer *answer);   // to JOB_SAVE, JOB_DELETE and JOB_RESTORE while edit_on()

// While edit_on() only.
void edit_build(void);
void edit_tap(int what);
void edit_key(Key key);
void edit_tick(void);
