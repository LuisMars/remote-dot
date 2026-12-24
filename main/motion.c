// SPDX-License-Identifier: GPL-3.0-or-later
#include "motion.h"

#include <math.h>

// Which way the sensor's z points: +1, out of the glass, as the board's map says. Lying on its back the Dot
// must read z near +1 g; if it reads -1 g there, this is -1.
#define GLASS_SIGN   1.0f
#define FACE_DOWN_G  (-0.8f)   // face down under this,
#define FACE_UP_G    (-0.3f)   // and up again over this
#define ONE_G_SLACK  0.15f     // only gravity: a Dot being moved about reads more or less
#define FACE_DOWN_MS 500
#define FACE_UP_MS   300
#define PICK_G       0.15f     // a change this large, twice in a row, ends the stillness: one is a knock
#define FOLLOW       0.2f      // where it rests is followed by this much a sample, so that a creep is none
#define STILL_MS     3000

void motion_pause(MotionState *m) { *m = (MotionState){.face_down = m->face_down}; }

Motion motion_feed(MotionState *m, float x, float y, float z, uint32_t now_ms)
{
    z *= GLASS_SIGN;
    bool down = z < FACE_DOWN_G && fabsf(sqrtf(x * x + y * y + z * z) - 1.0f) <= ONE_G_SLACK;
    if (!m->started) {   // how it starts is no event; after a pause it may have been on its face already
        *m = (MotionState){.started = true, .face_down = m->face_down || down, .since_ms = now_ms, .x = x, .y = y, .z = z};
        return MOTION_NONE;
    }
    Motion what = MOTION_NONE;
    if (now_ms - m->since_ms >= STILL_MS) m->still = true;
    float dx = x - m->x, dy = y - m->y, dz = z - m->z;
    if (sqrtf(dx * dx + dy * dy + dz * dz) <= PICK_G) {
        m->over = 0;
        m->x += FOLLOW * dx, m->y += FOLLOW * dy, m->z += FOLLOW * dz;
    } else if (++m->over >= 2) {
        m->over = 0;
        if (m->still) what = MOTION_PICKED_UP;
        m->still = false;
        m->x = x, m->y = y, m->z = z;
        m->since_ms = now_ms;
    }
    if (!(m->face_down ? z > FACE_UP_G : down)) m->turning = false;
    else {
        if (!m->turning) m->turning = true, m->turned_ms = now_ms;
        if (now_ms - m->turned_ms >= (m->face_down ? FACE_UP_MS : FACE_DOWN_MS)) {
            m->face_down = !m->face_down;
            m->turning = false;
            what = m->face_down ? MOTION_FACE_DOWN : MOTION_FACE_UP;
        }
    }
    return what;
}
