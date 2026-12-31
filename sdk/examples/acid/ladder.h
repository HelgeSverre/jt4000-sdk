/* The TB-303's diode ladder filter, for a signal four times oversampled (128 kHz).
 *
 * Four stages that load each other, the first with half the capacitor of the rest, and the
 * resonance fed back through a high-pass: that keeps the squelch off the lowest notes and the
 * bass in place when the resonance goes up. A soft limit on the feedback stands in for the
 * diodes; it holds the top of the resonance knob to a steady ring.
 *
 * The stage equations and the coefficient fits are the TB_303 mode of Open303's TeeBeeFilter
 * (https://github.com/RobinSchmidt/Open303, by Robin Schmidt, "ala mystran & kunn"), in single
 * precision; the feedback limit is acid's own. The cutoff and envelope figures in main.c come
 * from Open303 as well. Its licence:
 *
 * The MIT License
 *
 * Copyright (c) 2009 Robin Schmidt (www.rs-met.com)
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */
#ifndef ACID_LADDER_H
#define ACID_LADDER_H

#include "jt_dsp.h"

#define LADDER_OVER 4
#define LADDER_RATE ((float)JT_SAMPLE_RATE * LADDER_OVER)

typedef struct {
    float b, k, gain;                       /* set by ladder_set */
    float y1, y2, y3, y4, back, high;       /* the stages, and the high-pass in the feedback */
} ladder_t;

/* hz up to about 10000, resonance 0..1. Call it as often as the cutoff moves. */
static inline void ladder_set(ladder_t *f, float hz, float resonance) {
    float x = hz * (0.70710678f / LADDER_RATE);
    f->b = (0.00045522346f + 6.1922189f * x) / (1.0f + x * (12.358354f + 4.4156345f * x));
    float k = 16.998792f + x * (213.87126f + x * (614.95611f + x * (-476.47308f + x * (-5837.7917f + x * 7198.6997f))));
    f->gain = 2.0f * (1.0f + (k * (1.0f / 17.0f) - 1.0f) * resonance);
    f->k = k * resonance;
}

static inline float ladder_next(ladder_t *f, float x) {
    float back = f->k * jt_softclip(f->y4 * (2.0f / 3.0f));             /* slope 1, never past +-1 */
    f->high = 0.99266f * (f->high + back - f->back);                    /* high-pass at 150 Hz */
    f->back = back;
    x -= f->high;
    f->y1 += 2.0f * f->b * (x - f->y1 + f->y2);
    f->y2 += f->b * (f->y1 - 2.0f * f->y2 + f->y3);
    f->y3 += f->b * (f->y2 - 2.0f * f->y3 + f->y4);
    f->y4 += f->b * (f->y3 - 2.0f * f->y4);
    return f->gain * f->y4;
}

#endif
