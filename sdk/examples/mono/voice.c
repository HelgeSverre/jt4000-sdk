/* MONO's free-running oscillators, mixer and ladder run at 64 kHz. The
 * envelopes and DAC run at 32 kHz. Only the main loop talks to the panel. */
#include "mono.h"

#define SR ((float)JT_SAMPLE_RATE)
#define OVER 2
#define RATE_HI (OVER * SR)
#define CONTROL 8                           /* 4 kHz pitch and filter targets */

volatile uint32_t samples;
volatile int opening;                       /* modulated log cutoff, 0..1000 */
static volatile int hardware_res;

static int16_t p[PARAMS];
static jt_osc_t osc[3], previous[3];
static int fade[3];
static jt_env_t amp, filter;
static jt_lfo_t lfo;
static float pitch = 48, target = 48, velocity, bend, wheel;
static int remaining;
static bool played, killing;
static float level[3], width[3], offset[3], gain, drive, noise, bypass;
static float cutoff, resonance, g, z[4], dc;
static uint32_t seed;

static float limit(float x, float lo, float hi) {
    return x < lo ? lo : x > hi ? hi : x;
}

static void envelope(jt_env_t *e, int a) {
    /* jt_env_next aims at 1.2 on attack. It reaches 1 after ln(6) time
     * constants, whereas the SDK time setting represents three. */
    jt_env_set(e, SR, time_ms(p[a], true) * 1.67433f, time_ms(p[a + 1], false),
               p[a + 2] * 0.01f, time_ms(p[a + 3], false));
}

void voice_apply(const int16_t *values) {
    jt_irq_off();
    for (int i = 0; i < PARAMS; i++) p[i] = values[i];
    for (int i = 0; i < 3; i++) {
        const int16_t *v = p + i * OSC_SIZE;
        if (amp.stage && osc[i].wave != v[WAVE]) {
            previous[i] = osc[i];
            fade[i] = JT_AUDIO_BLOCK * OVER;
        }
        osc[i].wave = (uint8_t)v[WAVE];
        offset[i] = 12.0f * v[OCTAVE] + v[COARSE] + v[FINE] * 0.01f;
    }
    lfo.wave = (uint8_t)p[LFO_WAVE];
    jt_lfo_hz(&lfo, rate_hz(p[RATE]), SR / CONTROL);
    envelope(&amp, A_A);
    envelope(&filter, F_A);
    jt_irq_on();
}

void voice_init(const int16_t *values) {
    voice_apply(values);
    for (int i = 0; i < 3; i++) {
        osc[i].phase = 0.13f + i * 0.29f;
        width[i] = p[i * OSC_SIZE + WIDTH] * 0.01f;
        level[i] = p[i * OSC_SIZE + LEVEL] * 0.01f;
    }
    cutoff = p[CUT] / 127.0f;
    resonance = p[RES] / 127.0f;
    bypass = (float)p[MODE];
}

void voice_note(int key, int vel, bool attack, bool overlap) {
    uint32_t entropy = samples ^ (uint32_t)jt_pot(0) << 16 ^ jt_pot(1);
    jt_irq_off();
    if (!seed) seed = entropy | 1;
    if (key != target || !overlap) {
        target = (float)key;
        remaining = played && (overlap || p[ALWAYS]) ? glide_ms(p[GLIDE]) * 32 : 0;
        if (!remaining) pitch = target;
    }
    velocity = vel / 127.0f;
    played = true;
    killing = false;
    if (attack) {
        jt_env_gate(&amp, true);
        jt_env_gate(&filter, true);
    }
    jt_irq_on();
}

void voice_off(bool panic) {
    jt_irq_off();
    jt_env_gate(&amp, false);
    jt_env_gate(&filter, false);
    if (panic) {
        played = false;
        killing = true;
        hardware_res = 0;
    }
    jt_irq_on();
}

void voice_expression(int bend_value, int mod) {
    jt_irq_off();
    bend = bend_value * (2.0f / 8192.0f);
    wheel = mod * (0.5f / 127.0f);
    jt_irq_on();
}

/* The hardware follows the same envelope and LFO position as the digital
 * ladder. Drop resonance at rest because the physical filter follows the VCA. */
void voice_filter(void) {
    jt_irq_off();
    int cut = p[MODE] ? opening : 1000;
    int res = p[MODE] ? hardware_res : 0;
    jt_irq_on();
    jt_filter((uint16_t)cut, (uint16_t)res);
}

/* Adapted from examples/acid/main.c (8393bc5). Four trapezoidal one-poles.
 * Solve for the current input including all four stages' direct feedthrough,
 * then saturate inside the loop. The factor 2/3 makes the small-signal slope
 * of jt_softclip unity, so the onset of oscillation stays near k = 4. */
static float ladder(float x, float k) {
    float back = (1.0f - g) * (((z[0] * g + z[1]) * g + z[2]) * g + z[3]);
    float gg = g * g;
    float u = jt_softclip((2.0f / 3.0f) * (x * (1.0f + 0.55f * k) - k * back) / (1.0f + k * gg * gg));
    for (int s = 0; s < 4; s++) {
        float v = g * (u - z[s]);
        u = z[s] + v;
        z[s] = u + v;
    }
    return u;
}

/* As in acid, low-pass before taking every other sample. Butterworth,
 * 12.8 kHz at 64 kHz, three biquads with b1 = 2*b0, b2 = b0. */
static float decimate(float x) {
    static const float c[3][3] = {
        {0.18007010f, -0.32211918f, 0.04239958f},
        {0.20657208f, -0.36952738f, 0.19581571f},
        {0.27724678f, -0.49595412f, 0.60494124f},
    };
    static float state[3][2];
    for (int i = 0; i < 3; i++) {
        float b = c[i][0] * x, y = b + state[i][0];
        state[i][0] = 2.0f * b - c[i][1] * y + state[i][1];
        state[i][1] = b - c[i][2] * y;
        x = y;
    }
    return x;
}

/* The difference between two band-limited saws gives a pulse with both
 * edges corrected and zero average even away from 50% duty. */
static float oscillator(jt_osc_t *o, float duty) {
    if (o->wave != JT_WAVE_SQUARE) return jt_osc_next(o);
    jt_osc_t a = {o->phase, o->inc, JT_WAVE_SAW}, b = a;
    b.phase -= duty;
    if (b.phase < 0.0f) b.phase += 1.0f;
    float y = jt_osc_next(&b) - jt_osc_next(&a);
    o->phase = a.phase;
    return y;
}

/* A waveform change on a drone can leave a step as large as the whole
 * signal. Crossfade from the old phase and increment over one block. */
static float mix_osc(int i) {
    float y = oscillator(&osc[i], width[i]);
    if (fade[i]) {
        float old = oscillator(&previous[i], width[i]);
        y += (old - y) * (float)fade[i]-- / (JT_AUDIO_BLOCK * OVER);
    }
    return y * level[i];
}

static float random_sample(void) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return (float)(int32_t)seed * (1.0f / 2147483648.0f);
}

/* Interpolate the pole coefficient between updates. At 2x rate the
 * prewarp argument never exceeds 0.59 radians, even fully open. */
static float control(float width_step[3]) {
    if (remaining) {
        int n = remaining < CONTROL ? remaining : CONTROL;
        pitch += (target - pitch) * (float)n / (float)remaining;
        remaining -= n;
    }
    float mod = jt_lfo_next(&lfo);
    if (lfo.phase < lfo.inc) lfo.held = random_sample();
    float note = pitch + p[TRANSPOSE] + bend;
    for (int i = 0; i < 3; i++) {
        float hz = jt_note_hz(note + offset[i] + mod * (p[PITCH] * 0.01f + wheel));
        jt_osc_hz(&osc[i], limit(hz, 1.0f, 14000.0f), RATE_HI);
        float w = p[i * OSC_SIZE + WIDTH] * 0.01f + mod * p[PWM] * 0.004f;
        width_step[i] = (limit(w, 0.08f, 0.92f) - width[i]) * (0.25f / (CONTROL * OVER));
    }
    float oct = filter.level * p[AMOUNT] * 0.06f + mod * p[SWEEP] * 0.04f
              + (note - 48.0f) * p[TRACK] / 1200.0f + velocity * p[VEL_CUT] * 0.03f;
    float goal = limit(p[CUT] / 127.0f + oct / OCTAVES, 0.0f, 1.0f);
    cutoff += (goal - cutoff) * 0.2f;
    resonance += (p[RES] / 127.0f - resonance) * 0.08f;
    opening = (int)(1000.0f * cutoff + 0.5f);
    float a = cutoff_hz(cutoff) * (3.14159265f / RATE_HI), a2 = a * a;
    float t = a * (1.0f + a2 * (0.33333333f + a2 * (0.13333333f + a2 * 0.05396825f)));
    return (t / (1.0f + t) - g) / (CONTROL * OVER);
}

void render(int16_t *out, int n) {
    float ar = amp.r, fr = filter.r;
    if (killing) amp.r = filter.r = 0.06f;
    float dg = 0, dw[3] = {0};
    float volume = p[VOLUME] * 0.013f * (1.0f - (1.0f - velocity) * p[VEL_AMP] * 0.01f);
    float boost = 0.85f + p[DRIVE] * p[DRIVE] * 0.00035f;
    for (int s = 0; s < n; s++) {
        float env = jt_env_next(&amp);
        jt_env_next(&filter);
        if (!(s % CONTROL)) dg = control(dw);
        gain += (volume - gain) * 0.012f;
        noise += (p[NOISE] * 0.002f - noise) * 0.01f;
        drive += (boost - drive) * 0.01f;
        bypass += (p[MODE] - bypass) * 0.01f;
        float y = 0;
        for (int j = 0; j < OVER; j++) {
            float mix = random_sample() * noise;
            for (int i = 0; i < 3; i++) {
                level[i] += (p[i * OSC_SIZE + LEVEL] * 0.01f - level[i]) * 0.005f;
                width[i] += dw[i];
                mix += mix_osc(i);
            }
            float hot = mix * drive;
            float x = hot / jt_sqrt(1.0f + hot * hot);
            g += dg;
            float wet = ladder(x, 4.25f * resonance);
            y = decimate(wet + bypass * (x - wet));
        }
        /* Asymmetric pulses acquire DC in the saturators. Remove it at
         * 6 Hz before the VCA can turn it into a knock on each attack. */
        dc += 0.0011774f * (y - dc);
        /* Keep even a full-volume, overdriven mix on the curved part of
         * the SDK clipper. Above 0.8 the slope falls smoothly from one. */
        float x = (y - dc) * env * gain;
        if (x > 0.8f) x = 1.0f - 0.04f / (x - 0.6f);
        if (x < -0.8f) x = -1.0f - 0.04f / (x + 0.6f);
        out[s] = (int16_t)(30000.0f * jt_softclip(x));
    }
    amp.r = ar;
    filter.r = fr;
    hardware_res = amp.stage && !killing ? (int)(resonance * 1000.0f + 0.5f) : 0;
    samples += (uint32_t)n;
}
