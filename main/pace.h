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

// What the choice depends on.
typedef struct {
    Glass glass;
    uint32_t idle_ms;    // since the last use
    bool parked;         // the renderer is stopped
    bool listening;      // the infrared receiver is at work: the reader is left alone with the radio chip
    bool wanted;         // the screen shown would act on being laid face down
} Watch;

uint32_t motion_every(const Watch *w);   // ms from one sample to the next; 0: none is wanted
// ms of rest after a look; 0: no look. None with the screen off, or a tag lying near would keep waking it.
uint32_t tag_every(const Watch *w);

// The link to the infrared hardware, which is asked for and then waited for.
typedef struct {
    bool (*ready)(void);
    void (*ask)(void);
    bool (*stop)(void);              // whoever waits has given up
    uint32_t (*now)(void);           // ms
    void (*pause)(uint32_t ms);
} Link;
// true once it is ready. Asked for once, looked at every step_ms, given up after limit_ms.
bool link_wait(const Link *link, uint32_t limit_ms, uint32_t step_ms);

// The card is unmounted while the link starts. Zero to start.
typedef struct { bool had; uint32_t since; } CardAway;
void card_asked(CardAway *c, bool there, uint32_t now_ms);   // as the link is asked for
// Whether a job that writes to the card is to wait: the one that was there is not back yet.
bool card_to_wait(CardAway *c, bool there, uint32_t limit_ms, uint32_t now_ms);

// Waits for it, looking every step_ms, on link's clock.
void card_wait(CardAway *c, bool (*there)(void), const Link *link, uint32_t limit_ms, uint32_t step_ms);

// One request at a time. Zero to start. gone: there is no such hardware.
typedef struct { bool asked, gone; uint32_t at_ms; } Pace;

bool pace_due(const Pace *p, uint32_t every_ms, uint32_t now_ms);   // whether to ask now
void pace_asked(Pace *p, bool accepted, uint32_t now_ms);
void pace_answered(Pace *p, bool gone, uint32_t from_ms);           // from_ms: what the next wait counts from
