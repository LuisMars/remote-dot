// SPDX-License-Identifier: GPL-3.0-or-later
#include "chime.h"
#include <math.h>
#include <string.h>

#define PI      3.14159265f
#define ATTACK  (CHIME_RATE * 8 / 1000)    // a hard start clicks
#define RELEASE (CHIME_RATE * 40 / 1000)   // and so does a hard end

size_t chime_render(const uint16_t *notes, int16_t *out)
{
    int count = 0;
    while (count < CHIME_NOTES && notes[count]) count++;
    if (!count) return 0;
    size_t length = (size_t)(count - 1) * CHIME_STEP + CHIME_RING;
    memset(out, 0, length * sizeof *out);
    // two notes ring at once with some of a third: each gets a bit more than half
    float level = CHIME_PEAK * (count > 1 ? 0.6f : 0.8f);
    float decay = expf(-1.0f / (0.055f * CHIME_RATE));
    for (int k = 0; k < count; k++) {
        // a turning vector instead of a sine for every sample
        float turn = 2 * PI * notes[k] / CHIME_RATE, c = cosf(turn), s = sinf(turn);
        float x = 1, y = 0, fall = level;
        int16_t *at = out + k * CHIME_STEP;
        for (int i = 0; i < CHIME_RING; i++) {
            float gain = fall;
            if (i < ATTACK) gain *= 0.5f - 0.5f * cosf(PI * i / ATTACK);
            if (i > CHIME_RING - RELEASE) gain *= (float)(CHIME_RING - i) / RELEASE;
            at[i] = (int16_t)(at[i] + lrintf(gain * y));
            float turned = x * c - y * s;
            y = x * s + y * c;
            x = turned;
            fall *= decay;
        }
    }
    return length;
}
