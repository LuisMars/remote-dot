// SPDX-License-Identifier: GPL-3.0-or-later
// How often the accelerometer and the tag reader are asked: as seldom as what is wanted of them allows.
#pragma once

#include "rest.h"

#define MOTION_MS      100    // ten samples a second: enough to time the half second of lying face down
#define MOTION_DARK_MS 200    // five still catch a hand picking it up
// A look for a tag keeps the reader's field up for its window, then it rests: about one look every 1.2 s,
// which is soon enough for a tag held to the Dot and leaves the field off five sixths of the time.
#define TAG_WINDOW_MS  200
#define TAG_REST_MS    1000
// With the screen off, only for a linked tag to wake it: half the window, and about every 2 s.
#define TAG_DARK_WINDOW_MS 100
#define TAG_DARK_REST_MS   1900

// What the choice depends on.
typedef struct {
    Glass glass;
    uint32_t idle_ms;    // since the last use
    bool parked;         // the renderer is stopped
    bool listening;      // the infrared receiver is at work: the reader is left alone with the radio chip
    bool muted;          // laid face down it muted, and has not been turned back
    bool wanted;         // the screen shown would act on being laid face down
    bool tags;           // some remote opens with a tag
} Watch;

uint32_t motion_every(const Watch *w);   // ms from one sample to the next; 0: none is wanted
uint32_t tag_every(const Watch *w);      // ms of rest after a look; 0: no look
uint32_t tag_window(const Watch *w);     // ms the next look lasts

// One request at a time. Zero to start. gone: there is no such hardware.
typedef struct { bool asked, gone; uint32_t at_ms; } Pace;

bool pace_due(const Pace *p, uint32_t every_ms, uint32_t now_ms);   // whether to ask now
void pace_asked(Pace *p, bool accepted, uint32_t now_ms);
void pace_answered(Pace *p, bool gone, uint32_t from_ms);           // from_ms: what the next wait counts from
