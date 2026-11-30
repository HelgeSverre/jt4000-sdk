/* Virus-inspired 4-voice polyphonic wavetable synthesizer with 3D OLED visualization.
 *
 * Uses 16 wavetables (16 frames x 56 harmonics each) extracted from the Access Virus TI
 * and Virus C OS 6.6 ROM (tables.h). Each frame is synthesized into band-limited tables
 * in RAM for alias-free playback and rendered in real time as a 3D surface on the OLED.
 *
 *   keyboard / USB MIDI   play 4 voices (or drive the arpeggiator when ARP mode != OFF)
 *   panel buttons         select page (LED shows active page):
 *     OSC       left: Morph Pos    right: Phase Warp   SELECT: Wavetable (16 tables)
 *     LFO       left: LFO Rate     right: LFO -> Morph SELECT: LFO Wave (SIN/TRI/SQR/RND)
 *     FILTER    left: Analog Cut   right: Analog Res   SELECT: Env -> Morph (-100..+100%)
 *     AMP       left: Attack       right: Release      SELECT: Octave (-2..+2)
 *     ARP       left: Arp BPM      right: Sub / Detune SELECT: Arp Mode (OFF/UP/DN/U-D/RND)
 *     SETTINGS  left: Delay Mix    right: Reverb Mix   SELECT: Preset (8 factory patches)
 *   SELECT tap            cycle 3D view (TERRAIN, ORBIT, SPECTRUM) on any page
 *   hold SELECT + ARP     toggle Hold / Latch (square in top-right corner)
 *   hold SETTINGS + SEL   save current patch to EEPROM (1 s hold with countdown)
 *
 * Knobs take over a page's parameter once moved by ~90 counts so values never jump on
 * page changes. MIDI CC1 (mod wheel) sweeps Morph Pos; CC74/CC71 control analog filter.
 */
#include "jt4000.h"
#include "jt_dsp.h"
#include "tables.h"

#define SR ((float)JT_SAMPLE_RATE)
#define FX_SR 16000.0f
#define CONTROL_SR (SR / (float)JT_AUDIO_BLOCK)   /* 500 Hz */
#define VOICES 4
#define WAVE_N 128
#define WAVE_MASK (WAVE_N - 1)
#define BAND_N 64
#define BAND_MASK (BAND_N - 1)
#define TAPE_N 4096                               /* 256 ms at 16 kHz (8 KiB) */
#define HELD_MAX 8
#define STORE_AT 0x0400
#define STORE_TAG JT_TAG('W', 'T', '3', 'D')
#define SAVE_HOLD_MS 1000

enum { PG_OSC, PG_LFO, PG_FILTER, PG_AMP, PG_ARP, PG_SETTINGS, PAGES };
enum { VIZ_TERRAIN, VIZ_ORBIT, VIZ_SPECTRUM, VIZ_COUNT };
enum { ARP_OFF, ARP_UP, ARP_DOWN, ARP_UPDOWN, ARP_RAND, ARP_MODES };

static const char *const LFO_NAMES[4] = {"SINE", "TRI", "SQR", "RAND"};
static const char *const ARP_NAMES[ARP_MODES] = {"OFF", "UP", "DOWN", "U-D", "RAND"};
static const char *const VIZ_NAMES[VIZ_COUNT] = {"TERRAIN", "ORBIT", "SPECTRUM"};

/* ---- persistent patch state ---- */
typedef struct {
    uint8_t wt;           /* 0..15 wavetable index */
    uint8_t lfo_wave;     /* 0..3 */
    int8_t env_morph;     /* -10..+10 (steps of 10%) */
    int8_t octave;        /* -2..+2 */
    uint8_t arp_mode;     /* 0..4 */
    uint8_t viz;          /* 0..2 */
    uint8_t _pad[2];
    float knob[PAGES][2]; /* 0..1 per page, [0]=left(cutoff), [1]=right(res) */
} patch_t;

typedef struct {
    const char *name;
    patch_t p;
} preset_t;

static const preset_t PRESETS[] = {
    {"HARM PAD", {0,  JT_LFO_SINE,      5,  0, ARP_OFF,    VIZ_TERRAIN,  {0, 0},
                  {{0.25f, 0.20f}, {0.22f, 0.45f}, {0.82f, 0.15f}, {0.42f, 0.65f}, {0.45f, 0.35f}, {0.32f, 0.58f}}}},
    {"FORMANT",  {5,  JT_LFO_TRIANGLE,  7,  0, ARP_OFF,    VIZ_TERRAIN,  {0, 0},
                  {{0.18f, 0.12f}, {0.30f, 0.40f}, {0.88f, 0.22f}, {0.12f, 0.45f}, {0.50f, 0.25f}, {0.28f, 0.42f}}}},
    {"LIQMETAL", {7,  JT_LFO_SINE,      8,  0, ARP_UP,     VIZ_ORBIT,    {0, 0},
                  {{0.15f, 0.35f}, {0.38f, 0.30f}, {0.90f, 0.18f}, {0.02f, 0.35f}, {0.52f, 0.20f}, {0.45f, 0.48f}}}},
    {"DRAWBARS", {1,  JT_LFO_SINE,      0,  0, ARP_OFF,    VIZ_SPECTRUM, {0, 0},
                  {{0.42f, 0.08f}, {0.55f, 0.12f}, {0.85f, 0.10f}, {0.03f, 0.25f}, {0.45f, 0.40f}, {0.18f, 0.35f}}}},
    {"ROBOTWAR", {9,  JT_LFO_SQUARE,    6, -1, ARP_UPDOWN, VIZ_ORBIT,    {0, 0},
                  {{0.35f, 0.45f}, {0.48f, 0.50f}, {0.78f, 0.35f}, {0.02f, 0.28f}, {0.55f, 0.55f}, {0.38f, 0.25f}}}},
    {"VC VOCAL", {14, JT_LFO_SINE,      4,  0, ARP_OFF,    VIZ_TERRAIN,  {0, 0},
                  {{0.30f, 0.18f}, {0.18f, 0.52f}, {0.84f, 0.14f}, {0.48f, 0.72f}, {0.45f, 0.30f}, {0.35f, 0.65f}}}},
    {"VC BELL",  {15, JT_LFO_TRIANGLE, -6,  1, ARP_UP,     VIZ_SPECTRUM, {0, 0},
                  {{0.75f, 0.10f}, {0.25f, 0.20f}, {0.94f, 0.10f}, {0.01f, 0.58f}, {0.40f, 0.10f}, {0.48f, 0.62f}}}},
    {"FM GRIT",  {11, JT_LFO_RANDOM,    9, -1, ARP_OFF,    VIZ_TERRAIN,  {0, 0},
                  {{0.20f, 0.55f}, {0.52f, 0.35f}, {0.72f, 0.30f}, {0.04f, 0.32f}, {0.50f, 0.65f}, {0.22f, 0.30f}}}},
};
#define PRESET_COUNT ((int)(sizeof PRESETS / sizeof PRESETS[0]))

static patch_t cur;
static int preset_idx;

/* ---- synthesized wavetable RAM buffers (6 KiB total) ---- */
static int16_t wave_full[WT_FRAMES][WAVE_N];      /* harmonics 1..56, for notes below ~460 Hz */
static int16_t wave_band[WT_FRAMES][BAND_N];      /* harmonics 1..16, alias-free for high notes */

/* ---- audio engine state ---- */
typedef struct {
    float ph1, ph2, sub_ph;
    float inc1, inc2, sub_inc;
    jt_env_t amp, menv;
    float note, vel;
    uint32_t age;
    int8_t key;                                   /* MIDI note held, -1 when released */
    uint8_t use_band;
} voice_t;

static voice_t voice[VOICES];
static jt_lfo_t lfo;
static jt_tape_t tape;
static jt_reverb_t reverb;
static int16_t tape_buf[TAPE_N];

static struct {
    float morph_base;                             /* 0..1 */
    float warp_m, warp_inv_m, warp_inv_1m;        /* phase bend midpoint & reciprocals */
    float detune_ratio;                           /* unison osc2 ratio */
    float sub_lvl;                                /* -1 oct sub level */
    float lfo_morph;                              /* 0..1 */
    float env_morph;                              /* -1..+1 */
    float delay_samp, delay_fb, delay_mix, reverb_mix;
    float pitch_bend;                             /* semitones, -2..+2 */
    float mod_wheel;                              /* 0..1 */
    float octave_st;                              /* semitones */
    uint32_t arp_step_samples;
    uint8_t arp_mode;
    uint8_t hold;
} P;

static uint32_t voice_clock;
static volatile uint32_t audio_samples;
static volatile float live_morph;                 /* 0..15, read by 3D renderer */
static volatile float live_level;                 /* 0..1, read by 3D renderer */

/* ---- arpeggiator state ---- */
static struct {
    uint8_t held[HELD_MAX];
    uint8_t count;
    int8_t pos, dir;
    int8_t sounding;
    uint32_t next_sample;
} arp;

/* ---- helpers ---- */
static float clampf(float x, float lo, float hi) {
    return x < lo ? lo : (x > hi ? hi : x);
}

static int16_t clamp16(int32_t v) {
    if (v > 32767) return 32767;
    if (v < -32767) return -32767;
    return (int16_t)v;
}

static float ms_from(float x) {
    return jt_exp2(1.0f + x * 11.0f);             /* 2 ms .. 4096 ms */
}

/* Synthesize all 16 frames of wavetable `wt` from Fourier harmonics in tables.h.
 * Runs in the main loop (~2 ms on 170 MHz STM32G431); swaps each frame under irq_off. */
static void build_wavetable(int wt) {
    int32_t acc[WAVE_N];
    int16_t tmp_full[WAVE_N];
    int16_t tmp_band[BAND_N];

    for (int f = 0; f < WT_FRAMES; f++) {
        const wt_frame_spec_t *sp = &WT_SPECS[wt][f];
        for (int i = 0; i < WAVE_N; i++) acc[i] = 0;

        /* Harmonics 1..16 (int16 Q15) */
        for (int h = 0; h < WT_H_LO; h++) {
            int32_t c = sp->lo[h][0];
            int32_t s = sp->lo[h][1];
            if (!c && !s) continue;
            int step = (h + 1) * 2;
            int idx = 0;
            for (int i = 0; i < WAVE_N; i++) {
                int si = idx & 255;
                int ci = (si + 64) & 255;
                acc[i] += c * WT_SIN256[ci] + s * WT_SIN256[si];
                idx += step;
            }
        }
        for (int i = 0; i < BAND_N; i++) tmp_band[i] = clamp16(acc[i * 2] >> 15);

        /* Harmonics 17..56 (scaled int8) */
        if (sp->hi_scale > 0) {
            int32_t sc = (int32_t)sp->hi_scale;
            for (int h = 0; h < WT_H_HI; h++) {
                int32_t c = ((int32_t)sp->hi[h][0] * sc) / 127;
                int32_t s = ((int32_t)sp->hi[h][1] * sc) / 127;
                if (!c && !s) continue;
                int step = (WT_H_LO + h + 1) * 2;
                int idx = 0;
                for (int i = 0; i < WAVE_N; i++) {
                    int si = idx & 255;
                    int ci = (si + 64) & 255;
                    acc[i] += c * WT_SIN256[ci] + s * WT_SIN256[si];
                    idx += step;
                }
            }
        }
        for (int i = 0; i < WAVE_N; i++) tmp_full[i] = clamp16(acc[i] >> 15);

        jt_irq_off();
        for (int i = 0; i < WAVE_N; i++) wave_full[f][i] = tmp_full[i];
        for (int i = 0; i < BAND_N; i++) wave_band[f][i] = tmp_band[i];
        jt_irq_on();
    }
}

static void apply_params(void) {
    float morph = cur.knob[PG_OSC][0];
    float warp = cur.knob[PG_OSC][1];
    float lfo_rate = cur.knob[PG_LFO][0];
    float lfo_amt = cur.knob[PG_LFO][1];
    float atk = cur.knob[PG_AMP][0];
    float rel = cur.knob[PG_AMP][1];
    float bpm_k = cur.knob[PG_ARP][0];
    float sub_k = cur.knob[PG_ARP][1];
    float dly_k = cur.knob[PG_SETTINGS][0];
    float rev_k = cur.knob[PG_SETTINGS][1];

    float m = 0.5f - 0.43f * warp;
    float bpm = 60.0f + bpm_k * 120.0f;           /* 60..180 BPM */
    float att_ms = ms_from(atk * 0.85f);
    float rel_ms = ms_from(rel * 0.92f);
    float dec_ms = 80.0f + rel_ms * 0.45f;

    jt_irq_off();
    P.morph_base = morph;
    P.warp_m = m;
    P.warp_inv_m = 0.5f / m;
    P.warp_inv_1m = 0.5f / (1.0f - m);
    P.detune_ratio = jt_exp2((0.06f + 0.24f * warp) * (1.0f / 12.0f) * 0.14f); /* subtle -> lush detune */
    P.sub_lvl = sub_k * 0.55f;
    P.lfo_morph = lfo_amt;
    P.env_morph = (float)cur.env_morph * 0.1f;
    P.octave_st = (float)cur.octave * 12.0f;
    P.arp_mode = cur.arp_mode;
    P.arp_step_samples = (uint32_t)(SR * 15.0f / bpm);  /* 16th notes */

    lfo.wave = cur.lfo_wave;
    jt_lfo_hz(&lfo, 0.05f * jt_exp2(lfo_rate * 8.1f), CONTROL_SR);  /* 0.05..14 Hz */

    P.delay_samp = FX_SR * 0.19f;
    P.delay_fb = 0.25f + 0.48f * dly_k;
    P.delay_mix = dly_k * 0.55f;
    reverb.decay = 0.45f + 0.52f * rev_k;
    reverb.damp = 0.35f;
    P.reverb_mix = rev_k * 1.05f;

    for (int i = 0; i < VOICES; i++) {
        jt_env_set(&voice[i].amp, SR, att_ms, dec_ms, 0.78f, rel_ms);
        jt_env_set(&voice[i].menv, CONTROL_SR, att_ms * 0.7f, dec_ms * 0.9f, 0.25f, rel_ms);
    }
    jt_irq_on();

    jt_filter((uint16_t)(cur.knob[PG_FILTER][0] * 1000.0f),
              (uint16_t)(cur.knob[PG_FILTER][1] * 1000.0f));
}

/* ---- voice allocation (called from audio IRQ or under irq_off) ---- */
static void voice_on(int key, int velocity) {
    if (key < 0 || key > 127) return;
    int best = 0;
    float best_score = 1e9f;
    for (int i = 0; i < VOICES; i++) {
        voice_t *v = &voice[i];
        float score;
        if (v->key == key) { best = i; break; }
        if (v->amp.stage == 0) score = -1.0f;
        else if (v->key < 0) score = v->amp.level;
        else score = 2.0f + (float)v->age * 1e-6f;
        if (score < best_score) { best_score = score; best = i; }
    }
    voice_t *v = &voice[best];
    v->note = (float)key;
    v->key = (int8_t)key;
    v->vel = 0.35f + 0.65f * (float)velocity * (1.0f / 127.0f);
    v->age = ++voice_clock;
    v->ph2 = v->ph1 + 0.27f;
    if (v->ph2 >= 1.0f) v->ph2 -= 1.0f;
    jt_env_gate(&v->amp, true);
    jt_env_gate(&v->menv, true);
}

static void voice_off(int key) {
    for (int i = 0; i < VOICES; i++) {
        if (voice[i].key == key) {
            voice[i].key = -1;
            jt_env_gate(&voice[i].amp, false);
            jt_env_gate(&voice[i].menv, false);
        }
    }
}

static void all_notes_off(void) {
    for (int i = 0; i < VOICES; i++) {
        voice[i].key = -1;
        jt_env_gate(&voice[i].amp, false);
        jt_env_gate(&voice[i].menv, false);
    }
    arp.count = 0;
    arp.sounding = -1;
}

static void arp_add(int key) {
    for (int i = 0; i < arp.count; i++) if (arp.held[i] == key) return;
    if (arp.count >= HELD_MAX) return;
    int i = arp.count++;
    while (i > 0 && arp.held[i - 1] > key) {
        arp.held[i] = arp.held[i - 1];
        i--;
    }
    arp.held[i] = (uint8_t)key;
    if (arp.count == 1) {
        arp.pos = 0;
        arp.dir = 1;
        arp.next_sample = audio_samples;
    }
}

static void arp_remove(int key) {
    for (int i = 0; i < arp.count; i++) {
        if (arp.held[i] == key) {
            for (int j = i; j + 1 < arp.count; j++) arp.held[j] = arp.held[j + 1];
            arp.count--;
            break;
        }
    }
    if (arp.count == 0 && arp.sounding >= 0) {
        voice_off(arp.sounding);
        arp.sounding = -1;
    }
}

static void note_on(int key, int vel) {
    jt_irq_off();
    if (P.arp_mode == ARP_OFF) voice_on(key, vel);
    else arp_add(key);
    jt_irq_on();
}

static void note_off(int key) {
    if (P.hold) return;
    jt_irq_off();
    if (P.arp_mode == ARP_OFF) voice_off(key);
    else arp_remove(key);
    jt_irq_on();
}

/* ---- audio rendering (32 kHz interrupt, 64 samples per block) ---- */
static inline float warp_phase(float ph) {
    if (ph < P.warp_m) return ph * P.warp_inv_m;
    return 0.5f + (ph - P.warp_m) * P.warp_inv_1m;
}

static inline float wt_sample_full(const int16_t *w0, const int16_t *w1, float ff, float ph) {
    float idx = ph * (float)WAVE_N;
    int i0 = (int)idx & WAVE_MASK;
    int i1 = (i0 + 1) & WAVE_MASK;
    float pf = idx - (float)(int)idx;
    float a = (float)w0[i0] + (float)(w0[i1] - w0[i0]) * pf;
    float b = (float)w1[i0] + (float)(w1[i1] - w1[i0]) * pf;
    return (a + (b - a) * ff) * (1.0f / 32768.0f);
}

static inline float wt_sample_band(const int16_t *w0, const int16_t *w1, float ff, float ph) {
    float idx = ph * (float)BAND_N;
    int i0 = (int)idx & BAND_MASK;
    int i1 = (i0 + 1) & BAND_MASK;
    float pf = idx - (float)(int)idx;
    float a = (float)w0[i0] + (float)(w0[i1] - w0[i0]) * pf;
    float b = (float)w1[i0] + (float)(w1[i1] - w1[i0]) * pf;
    return (a + (b - a) * ff) * (1.0f / 32768.0f);
}

static void arp_step(void) {
    if (P.arp_mode == ARP_OFF || arp.count == 0) return;
    if ((int32_t)(audio_samples - arp.next_sample) < 0) return;
    arp.next_sample = audio_samples + P.arp_step_samples;

    if (arp.sounding >= 0) voice_off(arp.sounding);
    if (arp.pos >= arp.count) arp.pos = (int8_t)(arp.count - 1);
    if (arp.pos < 0) arp.pos = 0;

    int idx = arp.pos;
    if (P.arp_mode == ARP_RAND) {
        idx = (int)((jt_rand() + 1.0f) * 0.5f * (float)arp.count);
        if (idx >= arp.count) idx = arp.count - 1;
    }
    int key = arp.held[idx];
    voice_on(key, 108);
    arp.sounding = (int8_t)key;

    if (arp.count > 1) {
        switch (P.arp_mode) {
        case ARP_UP:
            arp.pos = (int8_t)((arp.pos + 1) % arp.count);
            break;
        case ARP_DOWN:
            arp.pos = (int8_t)((arp.pos + arp.count - 1) % arp.count);
            break;
        case ARP_UPDOWN:
            arp.pos += arp.dir;
            if (arp.pos >= arp.count - 1) { arp.pos = (int8_t)(arp.count - 1); arp.dir = -1; }
            else if (arp.pos <= 0) { arp.pos = 0; arp.dir = 1; }
            break;
        default:
            break;
        }
    }
}

static float fx_next(float in) {
    static float tone;
    float d = jt_tape_read(&tape, P.delay_samp);
    tone += (d - tone) * 0.5f;
    jt_tape_write(&tape, in + tone * P.delay_fb);
    float wet = d * P.delay_mix;
    return wet + jt_reverb_next(&reverb, in + wet * 0.5f) * P.reverb_mix;
}

static void render(int16_t *out, int n) {
    static float wet_now, wet_prev, half;
    static int alt;
    static float env_peak;

    arp_step();
    float lfo_val = jt_lfo_next(&lfo);            /* -1..+1 */

    float max_menv = 0.0f;
    float max_aenv = 0.0f;
    for (int v = 0; v < VOICES; v++) {
        voice_t *x = &voice[v];
        float me = jt_env_next(&x->menv);
        if (x->amp.stage != 0) {
            if (me > max_menv) max_menv = me;
            if (x->amp.level > max_aenv) max_aenv = x->amp.level;
            float hz = jt_note_hz(x->note + P.octave_st + P.pitch_bend);
            x->inc1 = hz / SR;
            x->inc2 = hz * P.detune_ratio / SR;
            x->sub_inc = hz * 0.5f / SR;
            x->use_band = hz >= 460.0f ? 1 : 0;
        }
    }

    float morph_norm = clampf(P.morph_base + P.mod_wheel * 0.7f
                              + lfo_val * P.lfo_morph * 0.5f
                              + max_menv * P.env_morph, 0.0f, 1.0f);
    float pos = morph_norm * (float)(WT_FRAMES - 1);
    live_morph = pos;
    env_peak += (max_aenv - env_peak) * 0.18f;
    live_level = env_peak;

    int f0 = (int)pos;
    if (f0 >= WT_FRAMES - 1) f0 = WT_FRAMES - 2;
    int f1 = f0 + 1;
    float ff = pos - (float)f0;

    const int16_t *wf0 = wave_full[f0];
    const int16_t *wf1 = wave_full[f1];
    const int16_t *wb0 = wave_band[f0];
    const int16_t *wb1 = wave_band[f1];

    for (int i = 0; i < n; i++) {
        float mix = 0.0f;
        for (int v = 0; v < VOICES; v++) {
            voice_t *x = &voice[v];
            float a = jt_env_next(&x->amp);
            if (x->amp.stage == 0) continue;

            x->ph1 += x->inc1;
            if (x->ph1 >= 1.0f) x->ph1 -= 1.0f;
            x->ph2 += x->inc2;
            if (x->ph2 >= 1.0f) x->ph2 -= 1.0f;

            float p1 = warp_phase(x->ph1);
            float p2 = warp_phase(x->ph2);
            float s;
            if (x->use_band) {
                s = wt_sample_band(wb0, wb1, ff, p1) + 0.65f * wt_sample_band(wb0, wb1, ff, p2);
            } else {
                s = wt_sample_full(wf0, wf1, ff, p1) + 0.65f * wt_sample_full(wf0, wf1, ff, p2);
            }
            if (P.sub_lvl > 0.01f) {
                x->sub_ph += x->sub_inc;
                if (x->sub_ph >= 1.0f) x->sub_ph -= 1.0f;
                s += jt_sin(x->sub_ph) * P.sub_lvl;
            }
            mix += s * a * x->vel;
        }

        float dry = mix * 0.34f;
        float y;
        if (alt ^= 1) {
            half = dry;
            y = dry + 0.5f * (wet_prev + wet_now);
        } else {
            wet_prev = wet_now;
            wet_now = fx_next(0.5f * (half + dry));
            y = dry + wet_prev;
        }
        y = jt_softclip(y * 1.15f);
        out[i] = (int16_t)(y * 30000.0f);
    }
    audio_samples += (uint32_t)n;
}

/* ---- 3D OLED visualization (128 x 32, 1-bit) ---- */

/* Draw a line segment with front-to-back horizon occlusion. */
static void draw_horizon_line(int x0, int y0, int x1, int y1, int8_t *horizon, bool bold) {
    int dx = x1 - x0;
    int dy = y1 - y0;
    int steps = dx < 0 ? -dx : dx;
    int ady = dy < 0 ? -dy : dy;
    if (ady > steps) steps = ady;
    if (steps == 0) {
        if (x0 >= 0 && x0 < JT_OLED_W && y0 >= 0 && y0 < JT_OLED_H && y0 <= horizon[x0]) {
            jt_oled_pixel(x0, y0, true);
            if (bold && y0 > 0) jt_oled_pixel(x0, y0 - 1, true);
            horizon[x0] = (int8_t)y0;
        }
        return;
    }
    float sx = (float)dx / (float)steps;
    float sy = (float)dy / (float)steps;
    float fx = (float)x0, fy = (float)y0;
    for (int i = 0; i <= steps; i++) {
        int x = (int)(fx + 0.5f);
        int y = (int)(fy + 0.5f);
        if (x >= 0 && x < JT_OLED_W && y >= 0 && y < JT_OLED_H) {
            if (y <= horizon[x]) {
                jt_oled_pixel(x, y, true);
                if (bold && y > 0) jt_oled_pixel(x, y - 1, true);
                horizon[x] = (int8_t)y;
            }
        }
        fx += sx;
        fy += sy;
    }
}

/* View 0: 3D Perspective Wavetable Terrain with hidden-line removal & glowing live slice. */
static void draw_3d_terrain(float t_sec, float pos, float lvl) {
    int8_t horizon[JT_OLED_W];
    for (int x = 0; x < JT_OLED_W; x++) horizon[x] = JT_OLED_H;

    /* Gentle camera yaw oscillation for unmistakable 3D depth */
    float yaw = 0.055f * jt_sin(t_sec * 0.14f);   /* turns (0..1 = 2pi) */
    float cy = jt_sin(yaw + 0.25f);
    float sy = jt_sin(yaw);
    float amp_scale = 0.28f + 0.16f * lvl;

    /* 8 slices across the 16 frames, drawn front (z = -1) to back (z = +1) */
    const int slices = 8;
    const int pts = 32;
    int active_slice = (int)(pos * (float)(slices - 1) / (float)(WT_FRAMES - 1) + 0.5f);
    if (active_slice < 0) active_slice = 0;
    if (active_slice >= slices) active_slice = slices - 1;

    for (int s = 0; s < slices; s++) {
        bool is_active = (s == active_slice);
        float z_norm = -1.0f + 2.0f * (float)s / (float)(slices - 1);
        int frame = (s * (WT_FRAMES - 1)) / (slices - 1);
        int f0 = frame, f1 = frame;
        float ff = 0.0f;
        if (is_active) {
            f0 = (int)pos;
            if (f0 >= WT_FRAMES - 1) f0 = WT_FRAMES - 2;
            f1 = f0 + 1;
            ff = pos - (float)f0;
            z_norm = -1.0f + 2.0f * (pos / (float)(WT_FRAMES - 1));
        }

        int prev_x = 0, prev_y = 0;
        for (int p = 0; p < pts; p++) {
            float x_norm = -1.0f + 2.0f * (float)p / (float)(pts - 1);
            int idx = (p * WAVE_N) / pts;
            float w = (float)wave_full[f0][idx];
            if (is_active) w += (float)(wave_full[f1][idx] - wave_full[f0][idx]) * ff;
            float y3 = (w * (1.0f / 32768.0f)) * amp_scale * (is_active ? 1.25f : 1.0f);

            /* Rotate around Y by yaw, then fixed pitch tilt */
            float xr = x_norm * cy - z_norm * sy;
            float zr = x_norm * sy + z_norm * cy;
            float yr = y3 + 0.42f * zr;           /* elevated camera look-down */
            float depth = zr + 2.35f;
            float inv_d = 1.0f / depth;

            int sx = 64 + (int)(xr * 112.0f * inv_d);
            int sy_px = 18 - (int)(yr * 34.0f * inv_d);

            if (p > 0) draw_horizon_line(prev_x, prev_y, sx, sy_px, horizon, is_active);
            prev_x = sx;
            prev_y = sy_px;
        }
    }
}

/* View 1: Continuously Rotating 3D Wireframe Wavetable Surface Mesh. */
static void draw_3d_orbit(float t_sec, float pos, float lvl) {
    const int NS = 5;
    const int NP = 17;
    int16_t px[5][17], py[5][17];

    float yaw = t_sec * 0.11f;
    yaw -= (float)(int)yaw;
    float cy = jt_sin(yaw + 0.25f);
    float sy = jt_sin(yaw);
    float cp = 0.84f, sp = 0.54f;                 /* ~33 deg elevation */
    float amp_scale = 0.34f + 0.18f * lvl;

    for (int s = 0; s < NS; s++) {
        int f = (s * (WT_FRAMES - 1)) / (NS - 1);
        float z = -0.85f + 1.70f * (float)s / (float)(NS - 1);
        for (int p = 0; p < NP; p++) {
            float x = -1.0f + 2.0f * (float)p / (float)(NP - 1);
            int idx = (p * WAVE_N) / NP;
            float y = (float)wave_full[f][idx] * (1.0f / 32768.0f) * amp_scale;

            float x1 = x * cy - z * sy;
            float z1 = x * sy + z * cy;
            float y2 = y * cp - z1 * sp;
            float z2 = y * sp + z1 * cp + 2.55f;
            float inv = 1.0f / z2;

            px[s][p] = (int16_t)(64 + (int)(x1 * 105.0f * inv));
            py[s][p] = (int16_t)(16 - (int)(y2 * 36.0f * inv));
        }
    }

    /* Draw waveform lines along X */
    for (int s = 0; s < NS; s++) {
        for (int p = 0; p + 1 < NP; p++) {
            jt_oled_line(px[s][p], py[s][p], px[s][p + 1], py[s][p + 1], true);
        }
    }
    /* Draw cross-ribs along Z to form a true 3D surface grid */
    for (int p = 0; p < NP; p += 4) {
        for (int s = 0; s + 1 < NS; s++) {
            jt_oled_line(px[s][p], py[s][p], px[s + 1][p], py[s + 1][p], true);
        }
    }

    /* Highlight live morph slice as a double-line ribbon on the surface */
    int f0 = (int)pos;
    if (f0 >= WT_FRAMES - 1) f0 = WT_FRAMES - 2;
    int f1 = f0 + 1;
    float ff = pos - (float)f0;
    float zm = -0.85f + 1.70f * (pos / (float)(WT_FRAMES - 1));
    int lx = 0, ly = 0;
    for (int p = 0; p < NP; p++) {
        float x = -1.0f + 2.0f * (float)p / (float)(NP - 1);
        int idx = (p * WAVE_N) / NP;
        float w = (float)wave_full[f0][idx] + (float)(wave_full[f1][idx] - wave_full[f0][idx]) * ff;
        float y = w * (1.0f / 32768.0f) * amp_scale * 1.15f;
        float x1 = x * cy - zm * sy;
        float z1 = x * sy + zm * cy;
        float y2 = y * cp - z1 * sp;
        float z2 = y * sp + z1 * cp + 2.55f;
        float inv = 1.0f / z2;
        int sx = 64 + (int)(x1 * 105.0f * inv);
        int sy_px = 16 - (int)(y2 * 36.0f * inv);
        if (p > 0) {
            jt_oled_line(lx, ly, sx, sy_px, true);
            jt_oled_line(lx, ly - 1, sx, sy_px - 1, true);
        }
        lx = sx;
        ly = sy_px;
    }
}

/* View 2: 3D Perspective Harmonic Towers of the active morphed frame (harmonics 1..16). */
static void draw_3d_spectrum(float t_sec, float pos, float lvl) {
    int f0 = (int)pos;
    if (f0 >= WT_FRAMES - 1) f0 = WT_FRAMES - 2;
    int f1 = f0 + 1;
    float ff = pos - (float)f0;
    const wt_frame_spec_t *s0 = &WT_SPECS[cur.wt][f0];
    const wt_frame_spec_t *s1 = &WT_SPECS[cur.wt][f1];

    /* Subtle perspective floor horizon */
    jt_oled_line(4, 29, 123, 29, true);
    jt_oled_line(14, 24, 113, 24, true);
    jt_oled_line(4, 29, 14, 24, true);
    jt_oled_line(123, 29, 113, 24, true);

    float sway = 2.0f * jt_sin(t_sec * 0.22f);
    float boost = 1.0f + 0.35f * lvl;

    for (int h = 0; h < WT_H_LO; h++) {
        float c0 = (float)s0->lo[h][0], si0 = (float)s0->lo[h][1];
        float c1 = (float)s1->lo[h][0], si1 = (float)s1->lo[h][1];
        float m0 = jt_sqrt(c0 * c0 + si0 * si0);
        float m1 = jt_sqrt(c1 * c1 + si1 * si1);
        float mag = (m0 + (m1 - m0) * ff) * (1.0f / 22000.0f) * boost;
        if (mag > 1.0f) mag = 1.0f;

        int x = 10 + h * 7 + (int)(sway * ((float)h - 7.5f) * 0.08f);
        int base_y = 28;
        int height = 2 + (int)(mag * 22.0f);
        int top_y = base_y - height;
        if (top_y < 2) top_y = 2;

        /* Front face of 3D bar (width 4) */
        jt_oled_line(x, top_y, x + 4, top_y, true);
        jt_oled_line(x, top_y, x, base_y, true);
        jt_oled_line(x + 4, top_y, x + 4, base_y, true);
        /* 3D extruded top & right side (+2, -2) */
        jt_oled_line(x, top_y, x + 2, top_y - 2, true);
        jt_oled_line(x + 4, top_y, x + 6, top_y - 2, true);
        jt_oled_line(x + 2, top_y - 2, x + 6, top_y - 2, true);
        jt_oled_line(x + 6, top_y - 2, x + 6, base_y - 2, true);
        jt_oled_line(x + 4, base_y, x + 6, base_y - 2, true);
    }
}

/* ---- minimal HUD helpers ---- */
static void fmt_int(int v, char *out) {
    char tmp[8];
    int n = 0;
    if (v < 0) { *out++ = '-'; v = -v; }
    do { tmp[n++] = (char)('0' + (v % 10)); v /= 10; } while (v);
    while (n) *out++ = tmp[--n];
    *out = 0;
}

static void draw_hud_banner(const char *left, const char *right) {
    /* Clear top 9 rows for legible HUD over 3D scene */
    for (int y = 0; y < 9; y++)
        for (int x = 0; x < JT_OLED_W; x++)
            jt_oled_pixel(x, y, false);
    jt_oled_text(0, 0, left);
    if (right && right[0]) {
        int len = 0;
        while (right[len]) len++;
        int rx = JT_OLED_W - len * 8;
        if (rx < 0) rx = 0;
        jt_oled_text(rx, 0, right);
    }
    jt_oled_line(0, 8, JT_OLED_W - 1, 8, true);
}

/* ---- panel input ---- */
/* Bit 0..5 = OSC, LFO, FILTER, AMP, ARP, SETTINGS; bit 6 = SELECT press */
static uint8_t read_buttons_raw(void) {
    uint8_t k = jt_keys_raw(0);
    uint8_t b = 0;
    if (jt_button_osc()) b |= 1u << 0;
    if (k & JT_KEY_LFO) b |= 1u << 1;
    if (k & JT_KEY_FILTER) b |= 1u << 2;
    if (k & JT_KEY_AMP) b |= 1u << 3;
    if (k & JT_KEY_ARP) b |= 1u << 4;
    if (jt_button_settings()) b |= 1u << 5;
    if (k & JT_KEY_SELECT) b |= 1u << 6;
    return b;
}

static void load_preset(int idx) {
    preset_idx = ((idx % PRESET_COUNT) + PRESET_COUNT) % PRESET_COUNT;
    cur = PRESETS[preset_idx].p;
    build_wavetable(cur.wt);
    apply_params();
}

int main(void) {
    int page = PG_OSC;
    int anchor[2], owns[2] = {0, 0};
    uint8_t btn_prev_raw = 0, btn_stable = 0, btn_last = 0;
    uint16_t kb_last = 0, kb_stable = 0, kb_playing = 0;
    int kb_quiet = 0;
    int32_t enc_last;
    uint32_t hud_until = 0;
    char hud_l[18], hud_r[10];
    uint32_t save_start = 0;
    bool save_done = false;
    bool sel_combo_used = false;
    uint8_t ev[4];

    jt_init();
    for (int i = 0; i < VOICES; i++) voice[i].key = -1;
    arp.sounding = -1;
    jt_tape_init(&tape, tape_buf, TAPE_N);

    /* Load saved patch from EEPROM if present, else Preset 0 */
    cur = PRESETS[0].p;
    jt_store_load(STORE_AT, STORE_TAG, &cur, (int)sizeof cur);
    if (cur.wt >= WT_COUNT) cur.wt = 0;
    if (cur.lfo_wave >= 4) cur.lfo_wave = 0;
    if (cur.arp_mode >= ARP_MODES) cur.arp_mode = 0;
    if (cur.viz >= VIZ_COUNT) cur.viz = 0;
    build_wavetable(cur.wt);
    apply_params();

    jt_audio_init(render);
    jt_usb_init();

    /* Discard initial noisy readings at start-up */
    for (int i = 0; i < 4; i++) {
        btn_prev_raw = read_buttons_raw();
        (void)jt_keyboard();
        jt_delay_ms(8);
    }
    btn_stable = btn_last = btn_prev_raw;
    enc_last = jt_encoder();
    anchor[0] = jt_pot(JT_ADC_CUTOFF);
    anchor[1] = jt_pot(JT_ADC_RESONANCE);
    jt_leds((uint8_t)(1u << page));

    /* Show wavetable name briefly at boot */
    hud_l[0] = 0;
    for (int i = 0; i < 8 && WT_NAMES[cur.wt][i]; i++) { hud_l[i] = WT_NAMES[cur.wt][i]; hud_l[i + 1] = 0; }
    hud_r[0] = '3'; hud_r[1] = 'D'; hud_r[2] = 0;
    hud_until = 1800;

    for (;;) {
        jt_delay_ms(8);
        uint32_t t_ms = audio_samples / 32u;

        /* Debounced buttons: two agreeing readings 8 ms apart */
        uint8_t raw = read_buttons_raw();
        if (raw == btn_prev_raw) btn_stable = raw;
        btn_prev_raw = raw;
        uint8_t pressed = (uint8_t)(btn_stable & ~btn_last);
        uint8_t released = (uint8_t)(~btn_stable & btn_last);
        btn_last = btn_stable;

        /* Hold SETTINGS + SELECT (1 s): save patch to EEPROM */
        if ((btn_stable & (1u << PG_SETTINGS)) && (btn_stable & (1u << 6))) {
            sel_combo_used = true;
            if (!save_start) { save_start = t_ms ? t_ms : 1; save_done = false; }
            uint32_t held_ms = t_ms - save_start;
            if (!save_done && held_ms >= SAVE_HOLD_MS) {
                jt_store_save(STORE_AT, STORE_TAG, &cur, (int)sizeof cur);
                save_done = true;
                const char *msg = "SAVED!";
                for (int i = 0; i <= 6; i++) hud_l[i] = msg[i];
                hud_r[0] = 0;
                hud_until = t_ms + 1400;
            }
        } else {
            save_start = 0;
            save_done = false;
        }

        /* Hold SELECT + ARP: toggle Hold / Latch */
        if ((btn_stable & (1u << 6)) && (pressed & (1u << PG_ARP))) {
            sel_combo_used = true;
            P.hold = !P.hold;
            if (!P.hold) {
                jt_irq_off();
                all_notes_off();
                jt_irq_on();
            }
            const char *msg = P.hold ? "HOLD: ON" : "HOLD: OFF";
            for (int i = 0; i < 10; i++) { hud_l[i] = msg[i]; if (!msg[i]) break; }
            hud_r[0] = 0;
            hud_until = t_ms + 1200;
        }

        /* Page buttons (ignored during SELECT combos or OSC+SETTINGS) */
        if (!(btn_stable & (1u << 6)) && !((btn_stable & 1u) && (btn_stable & 32u))) {
            static const char *const PG_NAMES[PAGES] = {"OSC", "LFO", "FILTER", "AMP", "ARP", "SPACE"};
            for (int i = 0; i < PAGES; i++) {
                if (pressed & (1u << i)) {
                    if (i != page) {
                        page = i;
                        jt_leds((uint8_t)(1u << page));
                        anchor[0] = jt_pot(JT_ADC_CUTOFF);
                        anchor[1] = jt_pot(JT_ADC_RESONANCE);
                        owns[0] = owns[1] = 0;
                    }
                    const char *pn = PG_NAMES[page];
                    for (int k = 0; k < 8; k++) { hud_l[k] = pn[k]; if (!pn[k]) break; }
                    const char *sub = (page == PG_OSC) ? WT_NAMES[cur.wt] :
                                      (page == PG_LFO) ? LFO_NAMES[cur.lfo_wave] :
                                      (page == PG_ARP) ? ARP_NAMES[cur.arp_mode] :
                                      (page == PG_SETTINGS) ? PRESETS[preset_idx].name : "";
                    for (int k = 0; k < 9; k++) { hud_r[k] = sub[k]; if (!sub[k]) break; }
                    hud_until = t_ms + 1400;
                }
            }
        }

        /* SELECT tap (on release, if not used in a combo): cycle 3D view */
        if (released & (1u << 6)) {
            if (!sel_combo_used) {
                cur.viz = (uint8_t)((cur.viz + 1) % VIZ_COUNT);
                const char *vn = VIZ_NAMES[cur.viz];
                hud_l[0] = '3'; hud_l[1] = 'D'; hud_l[2] = ' '; hud_l[3] = 0;
                for (int k = 0; k < 9; k++) { hud_l[3 + k] = vn[k]; if (!vn[k]) break; }
                hud_r[0] = 0;
                hud_until = t_ms + 1200;
            }
            sel_combo_used = false;
        }

        /* SELECT turn: 8 counts per click, keep remainder */
        int steps = (jt_encoder() - enc_last) / 8;
        if (steps) {
            enc_last += steps * 8;
            if (page == PG_OSC) {
                int w = ((int)cur.wt + steps) % WT_COUNT;
                if (w < 0) w += WT_COUNT;
                cur.wt = (uint8_t)w;
                build_wavetable(cur.wt);
                const char *wn = WT_NAMES[cur.wt];
                for (int k = 0; k < 9; k++) { hud_l[k] = wn[k]; if (!wn[k]) break; }
                fmt_int(cur.wt + 1, hud_r);
            } else if (page == PG_LFO) {
                int lw = ((int)cur.lfo_wave + steps) % 4;
                if (lw < 0) lw += 4;
                cur.lfo_wave = (uint8_t)lw;
                apply_params();
                const char *s = "LFO WAVE";
                for (int k = 0; k < 9; k++) hud_l[k] = s[k];
                const char *ln = LFO_NAMES[cur.lfo_wave];
                for (int k = 0; k < 6; k++) { hud_r[k] = ln[k]; if (!ln[k]) break; }
            } else if (page == PG_FILTER) {
                int em = cur.env_morph + steps;
                if (em < -10) em = -10;
                if (em > 10) em = 10;
                cur.env_morph = (int8_t)em;
                apply_params();
                const char *s = "ENV>WT";
                for (int k = 0; k < 7; k++) hud_l[k] = s[k];
                fmt_int(cur.env_morph * 10, hud_r);
            } else if (page == PG_AMP) {
                int oc = cur.octave + steps;
                if (oc < -2) oc = -2;
                if (oc > 2) oc = 2;
                cur.octave = (int8_t)oc;
                apply_params();
                const char *s = "OCTAVE";
                for (int k = 0; k < 7; k++) hud_l[k] = s[k];
                fmt_int(cur.octave, hud_r);
            } else if (page == PG_ARP) {
                int am = ((int)cur.arp_mode + steps) % ARP_MODES;
                if (am < 0) am += ARP_MODES;
                cur.arp_mode = (uint8_t)am;
                jt_irq_off();
                all_notes_off();
                jt_irq_on();
                apply_params();
                const char *s = "ARP";
                for (int k = 0; k < 4; k++) hud_l[k] = s[k];
                const char *an = ARP_NAMES[cur.arp_mode];
                for (int k = 0; k < 6; k++) { hud_r[k] = an[k]; if (!an[k]) break; }
            } else {
                load_preset(preset_idx + steps);
                const char *s = "PATCH";
                for (int k = 0; k < 6; k++) hud_l[k] = s[k];
                const char *pn = PRESETS[preset_idx].name;
                for (int k = 0; k < 9; k++) { hud_r[k] = pn[k]; if (!pn[k]) break; }
            }
            hud_until = t_ms + 1400;
        }

        /* Knobs: 90-count takeover per page */
        static const char *const KNOB_LBL[PAGES][2] = {
            {"MORPH", "WARP"},
            {"LFO HZ", "LFO>WT"},
            {"CUTOFF", "RESO"},
            {"ATTACK", "RELEASE"},
            {"BPM", "SUB"},
            {"DELAY", "REVERB"},
        };
        bool knob_changed = false;
        for (int i = 0; i < 2; i++) {
            int raw_p = jt_pot(i == 0 ? JT_ADC_CUTOFF : JT_ADC_RESONANCE);
            int d = raw_p - anchor[i];
            if (!owns[i] && (d > 90 || d < -90)) owns[i] = 1;
            if (!owns[i]) continue;
            float v = raw_p >= 4000 ? 1.0f : (float)raw_p * (1.0f / 4000.0f);
            float old = cur.knob[page][i];
            if (v - old > 0.005f || old - v > 0.005f) {
                cur.knob[page][i] = v;
                knob_changed = true;
                const char *kl = KNOB_LBL[page][i];
                for (int k = 0; k < 8; k++) { hud_l[k] = kl[k]; if (!kl[k]) break; }
                int val = (page == PG_ARP && i == 0) ? (int)(60.0f + v * 120.0f) : (int)(v * 100.0f + 0.5f);
                fmt_int(val, hud_r);
                hud_until = t_ms + 1200;
            }
        }
        if (knob_changed) apply_params();

        /* Touch keyboard: two equal readings to hold, three empty to release */
        uint16_t bits = jt_keyboard();
        if (bits && bits == kb_last) { kb_stable = bits; kb_quiet = 0; }
        else if (!bits && ++kb_quiet >= 3) kb_stable = 0;
        kb_last = bits;

        for (int k = 0; k < JT_KEYBOARD_KEYS; k++) {
            uint16_t mask = JT_KEYBOARD_BIT(k);
            int key = 47 + k;                     /* lowest key = B2 */
            if ((kb_stable & mask) && !(kb_playing & mask)) {
                note_on(key, 108);
                jt_midi_send(0x90, (uint8_t)key, 108);
            }
            if (!(kb_stable & mask) && (kb_playing & mask)) {
                note_off(key);
                jt_midi_send(0x80, (uint8_t)key, 0);
            }
        }
        kb_playing = kb_stable;

        /* USB MIDI & JT-4000M MIDI socket */
        while (jt_midi_get(ev)) {
            int kind = ev[0] & 0x0F;
            if (kind == 9 && ev[3]) {
                note_on(ev[2], ev[3]);
            } else if (kind == 8 || (kind == 9 && ev[3] == 0)) {
                note_off(ev[2]);
            } else if (kind == 0xB) {
                if (ev[2] == 1) P.mod_wheel = (float)ev[3] * (1.0f / 127.0f);
                else if (ev[2] == 74) { cur.knob[PG_FILTER][0] = (float)ev[3] * (1.0f / 127.0f); apply_params(); }
                else if (ev[2] == 71) { cur.knob[PG_FILTER][1] = (float)ev[3] * (1.0f / 127.0f); apply_params(); }
            } else if (kind == 0xE) {
                int bend = ((int)ev[3] << 7) | ev[2];
                P.pitch_bend = ((float)(bend - 8192) / 8192.0f) * 2.0f;
            }
        }

        /* ---- render 3D OLED frame ---- */
        jt_oled_clear();
        float t_sec = (float)audio_samples * (1.0f / SR);
        float pos = live_morph;
        float lvl = live_level;

        if (cur.viz == VIZ_TERRAIN) draw_3d_terrain(t_sec, pos, lvl);
        else if (cur.viz == VIZ_ORBIT) draw_3d_orbit(t_sec, pos, lvl);
        else draw_3d_spectrum(t_sec, pos, lvl);

        /* Subtle live morph position cursor along the bottom row */
        int mx = 4 + (int)(pos * (119.0f / (float)(WT_FRAMES - 1)));
        jt_oled_pixel(mx, 31, true);
        if (mx > 0) jt_oled_pixel(mx - 1, 31, true);
        if (mx < 127) jt_oled_pixel(mx + 1, 31, true);

        /* Hold indicator (3x3 square top-right) */
        if (P.hold) {
            for (int y = 0; y < 3; y++)
                for (int x = 125; x < 128; x++)
                    jt_oled_pixel(x, y, true);
        }

        /* Save hold countdown or parameter HUD */
        if (save_start && !save_done) {
            uint32_t held_ms = t_ms - save_start;
            draw_hud_banner("HOLD TO SAVE", "");
            int w = (int)((held_ms * 124u) / SAVE_HOLD_MS);
            if (w > 124) w = 124;
            for (int x = 2; x < 2 + w; x++) {
                jt_oled_pixel(x, 10, true);
                jt_oled_pixel(x, 11, true);
            }
        } else if (t_ms < hud_until) {
            draw_hud_banner(hud_l, hud_r);
        }

        jt_oled_flush();
    }
}
