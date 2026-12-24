// SPDX-License-Identifier: GPL-3.0-or-later
// Saving the screen: when it dims and turns off, and what a touch on a dark one does.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define DIM_AFTER_MS   15000    // unused this long, the screen dims,
#define OFF_AFTER_MS   60000    // and turns off; while teaching it only dims, this late
#define SLEEP_AFTER_MS 600000   // nothing is watched for any more but touch and buttons
#define DIM_SHARE      5        // dimmed: this fraction of the brightness set in KodeOS

typedef enum { GLASS_FULL, GLASS_DIM, GLASS_OFF } Glass;
typedef enum { USE_TOUCH, USE_KEY, USE_MOVE, USE_TAG } Use;
// Zero to start. used_ms: of the last use; eat_touch: the finger that is down only woke the screen.
typedef struct { Glass glass; uint32_t used_ms; bool eat_touch, stirred; } Rest;   // stirred: woken by motion alone

// Each tick: the state wanted now. busy: something is going on that the screen must not leave.
Glass rest_step(Rest *r, bool busy, bool teaching, uint32_t now_ms);
// The Dot was used; USE_TOUCH for a finger that is down. false: this touch only woke the screen.
bool rest_use(Rest *r, Use use, uint32_t now_ms);
// The finger left. false: it was one that only woke the screen.
bool rest_lift(Rest *r, uint32_t now_ms);

#define DIM_MIN 5         // per cent: the lowest lit brightness
#define ASK_AGAIN_MS 500   // a refused sleep or wake is asked again after this

// What the saver does to the screen, and hands on to the UI.
typedef struct {
    bool (*sleep)(bool off);             // false: not accepted
    bool (*brightness)(uint8_t percent);   // never stored
    void (*dark)(void);                  // the screen is going off
    void (*key)(int key, bool pressed);  // a physical button, for the UI
    bool (*on_remote)(void);             // the UI shows a remote's page, where a button does no more than send
} Panel;

// The screen as it is asked to be, and what is being held. Set up with saver_start.
typedef struct {
    Rest rest;
    const Panel *panel;
    uint8_t bright, pct;   // the brightness set in KodeOS, which is full; and what was last asked for
    bool off;              // what was last asked of the panel: asleep or awake
    uint32_t retry_at;     // after a refusal; 0 when none
    bool finger;           // a finger is down
    uint32_t keys;         // the buttons held, a bit each
} Saver;

void saver_start(Saver *s, const Panel *panel, uint8_t bright, uint32_t now_ms);
bool saver_use(Saver *s, Use use, uint32_t now_ms);           // false: a touch that only wakes the screen
bool saver_touch(Saver *s, bool pressed, uint32_t now_ms);    // whether the UI gets it
void saver_key(Saver *s, int key, bool pressed, uint32_t now_ms);   // to the UI, then the screen
void saver_step(Saver *s, bool working, bool teaching, uint32_t now_ms);
void saver_refused(Saver *s, uint32_t now_ms);                // what was last asked did not happen
