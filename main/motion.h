// SPDX-License-Identifier: GPL-3.0-or-later
// What the accelerometer says about the Dot being handled: picked up, or laid on its face and turned back.
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum { MOTION_NONE, MOTION_PICKED_UP, MOTION_FACE_DOWN, MOTION_FACE_UP } Motion;

// Zero to start. x, y, z: where it last came to rest, since_ms: when.
typedef struct {
    bool still, face_down;
    uint32_t since_ms;
    float x, y, z;
    bool started, turning;   // turning: on its way over, since turned_ms
    uint32_t turned_ms;
    uint8_t over;            // samples in a row away from where it rests
} MotionState;

// Sampling stops for a while: how it lies is kept, so that turning it back meanwhile still counts.
void motion_pause(MotionState *m);
// One sample: acceleration in g, z out of the glass. A Dot lying still reads 1 g upwards.
Motion motion_feed(MotionState *m, float x, float y, float z, uint32_t now_ms);
