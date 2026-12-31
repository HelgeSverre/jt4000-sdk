#ifndef MONO_H
#define MONO_H

#include "jt4000.h"
#include "jt_dsp.h"

/* The first PATCH_SIZE values fit in signed bytes on disk. The last six
 * belong to the instrument or the current performance. */
enum {
    WAVE, LEVEL, OCTAVE, COARSE, FINE, WIDTH, OSC_SIZE,
    LFO_WAVE = OSC_SIZE * 3, RATE, PITCH, SWEEP, PWM,
    CUT, RES, AMOUNT, F_A, F_D, F_S, F_R, TRACK, MODE,
    A_A, A_D, A_S, A_R, DRIVE, NOISE, VEL_AMP, VEL_CUT,
    GLIDE, ALWAYS, PRIORITY, MULTI, PATCH_SIZE,
    CHANNEL = PATCH_SIZE, TRANSPOSE, VOLUME, SLOT, OSC, LATCH, PARAMS
};
enum { LAST, LOW, HIGH };

static inline float time_ms(int value, bool attack) {
    return jt_exp2((float)value * (attack ? 0.12287712f : 0.13287712f));
}
static inline float rate_hz(int value) { return 0.05f * jt_exp2((float)value * 0.08643856f); }
static inline int glide_ms(int value) { return (value * value + 2) / 5; }
#define OCTAVES 9.228819f                  /* log2(12000 / 20) */
static inline float cutoff_hz(float position) { return 20.0f * jt_exp2(position * OCTAVES); }

void voice_init(const int16_t *values);
void voice_apply(const int16_t *values);
void voice_note(int key, int velocity, bool attack, bool overlap);
void voice_off(bool panic);
void voice_expression(int bend, int wheel);
void voice_filter(void);
void render(int16_t *out, int n);

extern volatile uint32_t samples;
extern volatile int opening;

#endif
