// SPDX-License-Identifier: GPL-3.0-or-later
// The UI's side of the app: it runs in one Active Object and never blocks.
// Everything slow is a Job for a worker task.
#pragma once

#include "motion.h"
#include "store.h"

#ifndef REMOTE_DOT_NFC   // the build without it has no reader and no tag rows
#define REMOTE_DOT_NFC 1
#endif

// The logical canvas. The Dot is used turned on its side, so its IR window points away from the user.
#define SCREEN_W 502
#define SCREEN_H 410
#define CORNER   114   // radius of the glass corners

// The top bar, and the middle of the arrow in it that goes Home.
#define BAR_H   60
#define ARROW_X 112
#define ARROW_Y (BAR_H / 2)
#define PALETTE_X 396   // the middle of the button on Home that opens the skins

typedef enum { JOB_LOAD, JOB_LISTEN, JOB_SEND, JOB_SAVE, JOB_SYNC, JOB_RESTORE, JOB_DELETE, JOB_SETTING } JobKind;
typedef struct { JobKind kind; Library *library; Remote *remote; const Signal *signal; int sends, skin; } Job;
typedef struct { JobKind kind; bool ok, cancelled; StoreResult store; uint32_t n, at_ms; uint16_t us[SIGNAL_MAX]; } Answer;

void submit(Job job);      // one outstanding job; pointers stay valid until its answer
void cancel_listen(void);  // JOB_LISTEN then answers with cancelled set, and with n and us if it had heard
bool ir_ready(void);       // false until the link to the infrared hardware is up: a listen hears nothing yet

typedef enum { FEEL_PRESS, FEEL_SENT, FEEL_FAILED, FEEL_WAITING, FEEL_HEARD, FEEL_AGAIN, FEEL_LEARNED,
               FEEL_UNCLEAR, FEEL_DONE, FEEL_HERE, FEEL_IDLE } Feel;   // HERE: heard, without a sound
void feel(Feel what);      // the spec's feedback table; never blocks. FEEL_IDLE turns the LED off

void ui_start(void);
void ui_tick(void);
void ui_key(Key key, bool pressed);
void ui_answer(const Answer *answer);
void ui_motion(Motion what);   // the Dot was laid on its face or turned back
bool ui_wants_motion(void);    // whether the accelerometer is worth reading
void ui_tag(const char *tag);  // an NFC tag came near
// For saving the screen.
bool ui_working(void);                 // a signal is going out, a button is held or something is being saved
bool ui_teaching(void);                // waiting for a remote or a tag
bool ui_muted(void);                   // laid face down it muted, and has not been turned back
bool ui_has_tags(void);                // some remote opens with a tag
bool ui_knows_tag(const char *tag);
void ui_skin(int index);    // in use at once, and stored when the worker is free
