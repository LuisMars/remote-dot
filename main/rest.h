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
typedef struct { Glass glass; uint32_t used_ms; bool eat_touch; } Rest;

// Each tick: the state wanted now. busy: something is going on that the screen must not leave.
Glass rest_step(Rest *r, bool busy, bool teaching, uint32_t now_ms);
// The Dot was used; USE_TOUCH for a finger that is down. false: this touch only woke the screen.
bool rest_use(Rest *r, Use use, uint32_t now_ms);
// The finger left. false: it was one that only woke the screen.
bool rest_lift(Rest *r, uint32_t now_ms);
