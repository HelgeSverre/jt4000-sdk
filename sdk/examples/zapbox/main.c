/* Zapbox: Pocket 2000s Psy/Goa FX & Alien Chatter Machine.
 *
 * Packs six classic 2000s psytrance / goa / darkpsy DSP engines into one playable handheld
 * alien raygun feeding a 16 kHz Bode Hilbert frequency-shifter spiral delay and the
 * JT-4000's real self-oscillating analog lowpass filter.
 *
 *   touch keys         SHOTS mode: 16 curated psy-FX triggers (zaps, bubbles, frogs, lasers)
 *                      GOA mode: Phrygian Dominant (Hijaz) pitched playable lead/FX
 *   SELECT turn        Bode Hilbert spiral shift (-180 Hz .. +180 Hz, 0 Hz center)
 *   SELECT tap         zap-kill / choke active voices and clear spiral tail
 *   hold SELECT + key  latch or unlatch continuous alien drone on that key
 *   CUTOFF, RESONANCE  real analog lowpass filter (with takeover; boots wide open)
 *
 *   OSC      tap: next FX engine (DARKFM, LASER, FROG, BOUNCE, ATARI, YOW)
 *            hold + key 1..6: pick engine | SELECT: pick engine | knobs: WARP, GRIT
 *   LFO      tap: next mod wave (S&H, SINE, DOWN, CHAOS)
 *            hold + key 1..4: wave | SELECT: target (PITCH, FILT, BOTH, WARP) | knobs: RATE, DEPTH
 *   FILTER   tap: Bode Hilbert spiral delay on / off
 *            hold + key 1..8: delay time | SELECT: spiral shift | knobs: MIX, FDBK
 *   AMP      tap: flip envelope sweep polarity (DOWN zap vs UP riser)
 *            hold + SELECT: octave (-1..+1) | knobs: DECAY, SWEEP
 *   ARP      tap: Meta-S&H Alien Chatter generator on / off
 *            hold + key 1..4: chatter style (DARK, FOREST, LASER, GOA) | SELECT: BPM | knobs: DENSE, CHAOS
 *   SETTINGS tap: toggle SHOTS (16 FX triggers) vs GOA (Hijaz pitched scale)
 *            hold + SELECT turn: USB MIDI out on/off | knobs: TIME, ENV->AF
 *            hold SETTINGS + hold SELECT (1 s): save settings to EEPROM
 *
 * Supports USB MIDI in/out and JT-4000M DIN MIDI socket input.
 */
#include "jt4000.h"
#include "jt_dsp.h"

#define SR ((float)JT_SAMPLE_RATE)
#define FX_SR 16000.0f
#define SPIRAL_LEN 4096                     /* 4096 * int16_t = 8192 B (256 ms at 16 kHz) */
#define SPIRAL_MASK (SPIRAL_LEN - 1)
#define DISP_STAGES 24                      /* 24-stage cascaded allpass laser disperser */
#define SCOPE_LEN 64
#define STORE_AT 0x0400
#define STORE_TAG JT_TAG('Z', 'A', 'P', 'B')
#define SAVE_HOLD_MS 1000

enum { BTN_OSC, BTN_LFO, BTN_FILTER, BTN_AMP, BTN_ARP, BTN_SETTINGS, BTNS };
enum { ENG_DARKFM, ENG_LASER, ENG_FROG, ENG_BOUNCE, ENG_ATARI, ENG_YOW, ENGINES };
enum { LW_SH, LW_SINE, LW_DOWN, LW_CHAOS, LFO_WAVES };
enum { LT_PITCH, LT_FILT, LT_BOTH, LT_WARP, LFO_TARGETS };
enum { CH_DARK, CH_FOREST, CH_LASER, CH_GOA, CHAT_STYLES };

static const char *const ENG_NAME[ENGINES] = {"DARKFM", "LASER", "FROG", "BOUNCE", "ATARI", "YOW"};
static const char *const LFO_WNAME[LFO_WAVES] = {"S&H", "SINE", "DOWN", "CHAOS"};
static const char *const LFO_TNAME[LFO_TARGETS] = {"PITCH", "FILT", "BOTH", "WARP"};
static const char *const CHAT_NAME[CHAT_STYLES] = {"DARK", "FRST", "LASR", "GOA"};

/* Phrygian Dominant (Hijaz / Goa) scale: 1, b2, 3, 4, 5, b6, b7 */
static const uint8_t GOA_SCALE[7] = {0, 1, 4, 5, 7, 8, 10};

/* 16 curated 2000s psy/goa FX shots for SHOTS mode */
typedef struct {
    const char *name;
    uint8_t engine;
    uint8_t note;
    uint8_t lfo_wave;
    uint8_t lfo_target;
    float warp, grit, decay, sweep;
    float lfo_rate, lfo_depth;
} shot_t;

static const shot_t SHOTS[16] = {
    /* 0..2: Darkpsy FM */
    {"ZAP!", ENG_DARKFM, 64, LW_SH,    LT_BOTH,  0.74f, 0.16f, 0.30f, -0.88f, 0.72f, 0.42f},
    {"BUBL", ENG_DARKFM, 54, LW_SH,    LT_FILT,  0.66f, 0.86f, 0.54f, -0.55f, 0.52f, 0.68f},
    {"ELEC", ENG_DARKFM, 72, LW_CHAOS, LT_BOTH,  0.92f, 0.48f, 0.46f, +0.64f, 0.85f, 0.65f},
    /* 3..5: 24-Stage Allpass Laser Disperser */
    {"PEW!", ENG_LASER,  68, LW_SINE,  LT_PITCH, 0.78f, 0.34f, 0.38f, -0.82f, 0.25f, 0.18f},
    {"SLNK", ENG_LASER,  52, LW_SH,    LT_WARP,  0.92f, 0.84f, 0.74f, -0.35f, 0.32f, 0.45f},
    {"UPZR", ENG_LASER,  74, LW_SINE,  LT_WARP,  0.22f, 0.68f, 0.50f, +0.86f, 0.42f, 0.30f},
    /* 6..8: Sub-Audio Pulse Frog / Fart / Zipper */
    {"FROG", ENG_FROG,   50, LW_SH,    LT_FILT,  0.78f, 0.38f, 0.44f, -0.76f, 0.48f, 0.55f},
    {"FART", ENG_FROG,   42, LW_DOWN,  LT_FILT,  0.64f, 0.18f, 0.58f, -0.92f, 0.22f, 0.48f},
    {"ZIPR", ENG_FROG,   62, LW_CHAOS, LT_BOTH,  0.88f, 0.88f, 0.56f, +0.72f, 0.82f, 0.62f},
    /* 9..11: Accelerating / Decelerating Bouncing Ball */
    {"BALL", ENG_BOUNCE, 60, LW_SINE,  LT_FILT,  0.82f, 0.35f, 0.70f, -0.60f, 0.28f, 0.25f},
    {"RMOD", ENG_BOUNCE, 67, LW_SH,    LT_BOTH,  0.94f, 0.68f, 0.58f, +0.48f, 0.66f, 0.48f},
    {"STUT", ENG_BOUNCE, 54, LW_CHAOS, LT_FILT,  0.52f, 0.88f, 0.74f, -0.82f, 0.54f, 0.52f},
    /* 12..13: Atari LFSR & Aliasing X-Sweep */
    {"ATRI", ENG_ATARI,  65, LW_SH,    LT_PITCH, 0.36f, 0.18f, 0.40f, -0.78f, 0.78f, 0.58f},
    {"XSWP", ENG_ATARI,  70, LW_SINE,  LT_WARP,  0.88f, 0.62f, 0.66f, -0.90f, 0.34f, 0.40f},
    /* 14..15: Nord Wavefolder Sandwich */
    {"YOW!", ENG_YOW,    56, LW_SINE,  LT_FILT,  0.82f, 0.76f, 0.50f, -0.72f, 0.44f, 0.52f},
    {"NUKE", ENG_YOW,    48, LW_CHAOS, LT_BOTH,  0.96f, 0.90f, 0.86f, +0.94f, 0.74f, 0.68f},
};

/* Engine defaults when switching engine via OSC */
static const float ENG_DEF[ENGINES][4] = {
    /* warp,  grit,  decay, sweep */
    {0.72f, 0.42f, 0.45f, 0.78f},           /* DARKFM */
    {0.80f, 0.62f, 0.52f, 0.75f},           /* LASER */
    {0.76f, 0.44f, 0.48f, 0.80f},           /* FROG */
    {0.82f, 0.45f, 0.65f, 0.65f},           /* BOUNCE */
    {0.68f, 0.38f, 0.46f, 0.82f},           /* ATARI */
    {0.84f, 0.76f, 0.54f, 0.74f},           /* YOW */
};

/* ---- persistent settings (saved to EEPROM via jt_store_save) ---- */
typedef struct {
    uint8_t engine;
    uint8_t goa_mode;                       /* 0 = SHOTS (16 FX), 1 = GOA (Hijaz scale) */
    uint8_t lfo_wave, lfo_target;
    uint8_t spiral_on, sweep_up, chat_style, midi_out;
    int8_t octave;
    uint8_t bpm;
    int16_t spiral_df;                      /* -180 .. +180 Hz */
    float warp, grit;                       /* OSC knobs */
    float lfo_rate, lfo_depth;              /* LFO knobs */
    float spiral_mix, spiral_fb;            /* FILTER knobs */
    float decay, sweep;                     /* AMP knobs */
    float arp_dense, arp_chaos;             /* ARP knobs */
    float spiral_time, env_to_af;           /* SETTINGS knobs */
} cfg_t;

static cfg_t cfg = {
    .engine = ENG_DARKFM,
    .goa_mode = 0,
    .lfo_wave = LW_SH,
    .lfo_target = LT_BOTH,
    .spiral_on = 1,
    .sweep_up = 0,
    .chat_style = CH_DARK,
    .midi_out = 1,
    .octave = 0,
    .bpm = 142,
    .spiral_df = 42,
    .warp = 0.72f,
    .grit = 0.42f,
    .lfo_rate = 0.52f,
    .lfo_depth = 0.45f,
    .spiral_mix = 0.48f,
    .spiral_fb = 0.68f,
    .decay = 0.48f,
    .sweep = 0.78f,
    .arp_dense = 0.72f,
    .arp_chaos = 0.48f,
    .spiral_time = 0.55f,
    .env_to_af = 0.35f,
};

/* ---- math & string helpers (no C stdlib) ---- */
static inline float clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }
static inline float absf(float x) { return x < 0.0f ? -x : x; }

/* jt_sin requires phase strictly in [0, 1). Wrap safely for any bounded float. */
static inline float wrap01(float p) {
    p -= (float)(int)p;
    if (p < 0.0f) p += 1.0f;
    if (p >= 1.0f) p -= 1.0f;
    return p;
}

static inline float fast_sin(float p) { return jt_sin(wrap01(p)); }
static inline float fast_cos(float p) { return jt_sin(wrap01(p + 0.25f)); }

static char *append_str(char *dst, const char *src, char *end) {
    while (*src && dst < end) *dst++ = *src++;
    *dst = 0;
    return dst;
}

static char *append_int(char *dst, int v, char *end) {
    char tmp[12];
    int n = 0;
    if (v < 0) { if (dst < end) *dst++ = '-'; v = -v; }
    if (v == 0) tmp[n++] = '0';
    while (v > 0 && n < 11) { tmp[n++] = (char)('0' + v % 10); v /= 10; }
    while (n > 0 && dst < end) *dst++ = tmp[--n];
    *dst = 0;
    return dst;
}

/* ---- fast PRNG (xorshift32) ---- */
static volatile uint32_t rng_state = 0x5A9B3C7Du;

static uint32_t fast_u32(void) {
    uint32_t x = rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_state = x;
    return x;
}

static float fast_rand01(void) { return (float)(fast_u32() >> 8) * (1.0f / 16777216.0f); }
static float fast_noise(void) { return (float)(int32_t)fast_u32() * (1.0f / 2147483648.0f); }

/* ---- shared state between main loop and render() ---- */
static volatile uint32_t samples;
static volatile uint8_t arp_on;
static volatile uint8_t arp_beat_flash;
static volatile uint8_t trig_flash;
static volatile uint8_t trig_count;
static volatile int8_t drone_key = -1;
static volatile float master_env;
static volatile float spiral_env;
static volatile float live_lfo;
static volatile int8_t scope_buf[SCOPE_LEN];

/* Lock-free MIDI out queue (written in render() for Meta-S&H chatter, drained in main loop) */
#define MIDI_Q_LEN 32
static struct { uint8_t status, d1, d2; } midi_q[MIDI_Q_LEN];
static volatile uint8_t midi_q_w, midi_q_r;

static void queue_midi(uint8_t status, uint8_t d1, uint8_t d2) {
    uint8_t next = (uint8_t)((midi_q_w + 1u) & (MIDI_Q_LEN - 1u));
    if (next == midi_q_r) return;
    midi_q[midi_q_w].status = status;
    midi_q[midi_q_w].d1 = d1;
    midi_q[midi_q_w].d2 = d2;
    midi_q_w = next;
}

/* ---- active FX synth voice state (written under jt_irq_off / inside render) ---- */
typedef struct {
    uint8_t active;
    uint8_t held;
    uint8_t engine;
    uint8_t lfo_wave, lfo_target;
    uint8_t midi_note;
    int8_t shot_idx;                        /* 0..15 if triggered as a shot, -1 otherwise */
    float note;                             /* MIDI note (fractions allowed) */
    float vel;
    float warp, grit, decay, sweep;         /* sweep in -1..+1 */
    float lfo_rate, lfo_depth;
    /* Envelopes */
    float amp_env, mod_env;
    float amp_atk, amp_dec, amp_rel;
    float mod_dec;
    float sustain;
    uint8_t stage;                          /* 0 idle, 1 attack, 2 decay/sustain, 3 release */
    /* Engine oscillators & filters */
    float car_ph, mod_ph, mod_prev;
    float aux_ph;                           /* frog exciter / laser impulse / bounce LFO */
    float bounce_t;                         /* 0..1 bounce progress */
    float lfo_ph, lfo_held, lfo_slew;
    uint16_t lfsr;
    float lfsr_ph, lfsr_out;
    float crush_ph, crush_hold;
    uint8_t laser_imp;                      /* remaining sharp impulse samples */
    float laser_fb_z, laser_dc_x, laser_dc_y;
    float dc_x, dc_y;
    jt_svf_t svf;
} fx_voice_t;

static fx_voice_t V;
static float disp_s[DISP_STAGES];           /* 24-stage allpass state: H(z)=(a+z^-1)/(1+a z^-1) */

/* ---- Bode Hilbert Frequency-Shifter Spiral Delay (16 kHz, 8 KiB) ---- */
static int16_t spiral_buf[SPIRAL_LEN];      /* 8192 B in .bss */

/* Olli Niemitalo 4+4 Hilbert allpass coefficients (a_k^2 for H(z)=(z^-2 - c)/(1 - c z^-2)):
 * Verified +/-0.5 deg quadrature across 30 Hz..7500 Hz at 16 kHz (>41 dB image rejection). */
static const float HILB_CA[4] = {0.4794009f, 0.8762185f, 0.9765976f, 0.9974993f};
static const float HILB_CB[4] = {0.1617585f, 0.7330289f, 0.9453497f, 0.9905992f};

static struct {
    uint16_t w;
    float sa1[4], sa2[4];
    float sb1[4], sb2[4];
    float az1;
    float q_ph;
    float hp_x, hp_y, lp_y;
} spiral;

/* Meta-S&H Alien Chatter sequencer state */
static struct {
    int32_t step_left;
    uint8_t step;
    uint8_t last_midi;
} chat;

/* Precomputed block parameters (copied in main loop, read in render) */
static struct {
    uint8_t engine, goa_mode, lfo_wave, lfo_target;
    uint8_t spiral_on, sweep_up, chat_style, midi_out;
    int8_t octave;
    float warp, grit, decay, sweep;
    float lfo_rate, lfo_depth;
    float spiral_mix, spiral_fb, spiral_delay, spiral_df_inc;
    float step_samples, arp_dense, arp_chaos;
} P;

static void sync_params(void) {
    P.engine = cfg.engine;
    P.goa_mode = cfg.goa_mode;
    P.lfo_wave = cfg.lfo_wave;
    P.lfo_target = cfg.lfo_target;
    P.spiral_on = cfg.spiral_on;
    P.sweep_up = cfg.sweep_up;
    P.chat_style = cfg.chat_style;
    P.midi_out = cfg.midi_out;
    P.octave = cfg.octave;
    P.warp = cfg.warp;
    P.grit = cfg.grit;
    P.decay = cfg.decay;
    P.sweep = cfg.sweep;
    P.lfo_rate = cfg.lfo_rate;
    P.lfo_depth = cfg.lfo_depth;
    P.spiral_mix = cfg.spiral_on ? cfg.spiral_mix * 0.85f : 0.0f;
    P.spiral_fb = cfg.spiral_on ? (0.10f + 0.78f * cfg.spiral_fb) : 0.0f;
    P.spiral_delay = 240.0f + 3700.0f * cfg.spiral_time;    /* 15 ms .. 246 ms at 16 kHz */
    P.spiral_df_inc = (float)cfg.spiral_df / FX_SR;
    P.step_samples = SR * 15.0f / (float)cfg.bpm;           /* 16th note at 32 kHz */
    P.arp_dense = 0.18f + 0.82f * cfg.arp_dense;
    P.arp_chaos = cfg.arp_chaos;
}

static uint8_t goa_key_note(int k, int8_t octave) {
    int base = 52 + (int)octave * 12;                       /* E3 = 52 at octave 0 */
    int deg = k % 7;
    int oct = k / 7;
    int n = base + oct * 12 + GOA_SCALE[deg];
    if (n < 28) n = 28;
    if (n > 96) n = 96;
    return (uint8_t)n;
}

static void clear_disperser(void) {
    volatile float *p = disp_s;
    for (int i = 0; i < DISP_STAGES; i++) p[i] = 0.0f;
    V.laser_fb_z = 0.0f;
    V.laser_dc_x = 0.0f;
    V.laser_dc_y = 0.0f;
}

static void clear_spiral_tail(void) {
    volatile int16_t *p = spiral_buf;
    for (int i = 0; i < SPIRAL_LEN; i++) p[i] = 0;
    for (int i = 0; i < 4; i++) {
        spiral.sa1[i] = spiral.sa2[i] = 0.0f;
        spiral.sb1[i] = spiral.sb2[i] = 0.0f;
    }
    spiral.az1 = spiral.hp_x = spiral.hp_y = spiral.lp_y = 0.0f;
}

static float block_decay_coeff(float sec) {
    /* Exponential multiplier per 2 ms block (500 Hz) to drop ~60 dB in sec */
    if (sec < 0.03f) sec = 0.03f;
    return jt_exp2(-10.0f / (sec * 500.0f));
}

/* Trigger the FX voice. Call from render() or with interrupts off. */
static void trigger_voice(uint8_t engine, float note, float vel,
                          float warp, float grit, float decay, float sweep,
                          uint8_t lfo_wave, uint8_t lfo_target,
                          float lfo_rate, float lfo_depth,
                          bool held, int8_t shot_idx) {
    if (V.engine != engine) {
        clear_disperser();
        V.svf.s1 = V.svf.s2 = 0.0f;
    }
    V.active = 1;
    V.held = held ? 1 : 0;
    V.engine = engine;
    V.note = clampf(note, 24.0f, 102.0f);
    V.midi_note = (uint8_t)(V.note + 0.5f);
    V.vel = clampf(vel, 0.25f, 1.0f);
    V.warp = clampf(warp, 0.0f, 1.0f);
    V.grit = clampf(grit, 0.0f, 1.0f);
    V.decay = clampf(decay, 0.0f, 1.0f);
    V.sweep = clampf(sweep, -1.0f, 1.0f);
    V.lfo_wave = lfo_wave;
    V.lfo_target = lfo_target;
    V.lfo_rate = clampf(lfo_rate, 0.0f, 1.0f);
    V.lfo_depth = clampf(lfo_depth, 0.0f, 1.0f);
    V.shot_idx = shot_idx;

    /* Envelopes: 500 Hz block-rate */
    float dec_sec = 0.055f + 2.15f * V.decay * V.decay;
    V.amp_atk = (engine == ENG_LASER) ? 1.0f : 0.65f;
    V.amp_dec = block_decay_coeff(dec_sec);
    V.amp_rel = block_decay_coeff(0.06f + 0.35f * V.decay);
    V.mod_dec = block_decay_coeff(dec_sec * 0.68f);
    V.sustain = (engine == ENG_LASER && shot_idx >= 0) ? 0.25f : 0.72f;
    V.stage = 1;
    V.mod_env = 1.0f;
    if (engine == ENG_LASER) {
        V.amp_env = 1.0f;
        V.stage = 2;
        V.laser_imp = 2;                    /* 2-sample sharp impulse for instant PEW! */
    } else if (V.amp_env < 0.15f) {
        V.amp_env = 0.15f;
    }

    /* Reset transient phases for punchy, consistent psy hits */
    V.aux_ph = 0.0f;
    V.bounce_t = 0.0f;
    V.lfo_held = fast_noise();
    if (V.lfsr == 0) V.lfsr = 0x155u;
    V.lfsr ^= (uint16_t)(fast_u32() & 0x1FFu);
    if (V.lfsr == 0) V.lfsr = 0x1A5u;

    trig_flash = 16;                        /* ~130 ms visual raygun laser flash */
    trig_count++;
}

static void trigger_shot(int idx, bool held) {
    const shot_t *s = &SHOTS[idx & 15];
    float pitch = (float)s->note + (float)P.octave * 12.0f;
    trigger_voice(s->engine, pitch, 0.95f,
                  s->warp, s->grit, s->decay, s->sweep,
                  s->lfo_wave, s->lfo_target, s->lfo_rate, s->lfo_depth,
                  held, (int8_t)(idx & 15));
}

static void trigger_goa_note(float note, float vel, bool held) {
    float sw = P.sweep_up ? P.sweep : -P.sweep;
    trigger_voice(P.engine, note, vel,
                  P.warp, P.grit, P.decay, sw,
                  P.lfo_wave, P.lfo_target, P.lfo_rate, P.lfo_depth,
                  held, -1);
}

static void zap_kill(void) {
    jt_irq_off();
    V.active = 0;
    V.held = 0;
    V.amp_env = 0.0f;
    V.mod_env = 0.0f;
    V.stage = 0;
    drone_key = -1;
    clear_disperser();
    clear_spiral_tail();
    V.svf.s1 = V.svf.s2 = 0.0f;
    jt_irq_on();
}

/* ---- Meta-S&H Alien Chatter sequencer (runs inside render() on sample clock) ---- */
static void chat_step(void) {
    int s = chat.step;
    chat.step = (uint8_t)((s + 1) & 15);
    if ((s & 3) == 0) arp_beat_flash = 1;

    /* Meta-S&H trigger gate: beat accents more likely, chaos skips or doubles */
    float prob = P.arp_dense;
    if ((s & 3) == 0) prob = clampf(prob + 0.18f, 0.0f, 1.0f);
    if (fast_rand01() > prob) return;

    float ch = P.arp_chaos;
    uint8_t sent_note = 60;

    if (P.chat_style == CH_GOA || P.goa_mode) {
        /* Phrygian Dominant alien acid/goa riff with S&H warp/sweep mutations */
        static const uint8_t GOA_PAT[16] = {0, 0, 7, 1, 0, 4, 7, 5, 0, 1, 4, 8, 7, 5, 1, 10};
        int k = GOA_PAT[s] + (fast_rand01() < ch * 0.45f ? (int)(fast_u32() % 6u) : 0);
        if (k > 15) k -= 7;
        uint8_t n = goa_key_note(k, P.octave);
        float w = clampf(P.warp + (fast_rand01() - 0.5f) * ch * 0.7f, 0.1f, 1.0f);
        float g = clampf(P.grit + (fast_rand01() - 0.5f) * ch * 0.7f, 0.05f, 1.0f);
        float d = clampf(0.18f + 0.40f * P.decay + (fast_rand01() - 0.5f) * ch * 0.3f, 0.08f, 0.75f);
        float sw = (fast_rand01() < ch * 0.35f) ? +P.sweep : -P.sweep;
        uint8_t eng = (P.chat_style == CH_GOA) ? P.engine : (uint8_t)((P.engine + (fast_rand01() < ch * 0.35f ? (fast_u32() % ENGINES) : 0u)) % ENGINES);
        trigger_voice(eng, (float)n, (s & 3) == 0 ? 0.98f : 0.78f,
                      w, g, d, sw,
                      LW_SH, LT_BOTH, 0.45f + 0.45f * ch, 0.35f + 0.55f * ch,
                      false, -1);
        sent_note = n;
    } else {
        /* Curated Meta-S&H alien chatter across thematic shot pools */
        static const uint8_t DARK_POOL[8]   = {0, 1, 2, 12, 13, 14, 1, 0};
        static const uint8_t FOREST_POOL[8] = {6, 7, 8, 1, 9, 11, 6, 14};
        static const uint8_t LASER_POOL[8]  = {3, 4, 5, 9, 10, 13, 3, 15};
        const uint8_t *pool = (P.chat_style == CH_FOREST) ? FOREST_POOL :
                              (P.chat_style == CH_LASER)  ? LASER_POOL : DARK_POOL;
        int idx = pool[(fast_u32() ^ (uint32_t)s) & 7u];
        if (fast_rand01() < ch * 0.35f) idx = (int)(fast_u32() & 15u);
        const shot_t *sh = &SHOTS[idx];
        float p_jit = (fast_rand01() - 0.5f) * (6.0f + 20.0f * ch);
        float w = clampf(sh->warp + (fast_rand01() - 0.5f) * ch * 0.45f, 0.10f, 1.0f);
        float g = clampf(sh->grit + (fast_rand01() - 0.5f) * ch * 0.45f, 0.08f, 1.0f);
        float d = clampf(sh->decay * (0.45f + 0.55f * P.decay), 0.10f, 0.70f);
        float sw = sh->sweep * (fast_rand01() < ch * 0.25f ? -1.0f : 1.0f);
        float note = (float)sh->note + (float)P.octave * 12.0f + p_jit;
        trigger_voice(sh->engine, note, (s & 3) == 0 ? 0.96f : 0.78f,
                      w, g, d, sw,
                      LW_SH, sh->lfo_target,
                      clampf(sh->lfo_rate + 0.25f * ch, 0.1f, 1.0f),
                      clampf(sh->lfo_depth + 0.25f * ch, 0.1f, 1.0f),
                      false, (int8_t)idx);
        sent_note = V.midi_note;
    }

    if (P.midi_out) {
        if (chat.last_midi) queue_midi(0x80, chat.last_midi, 0);
        queue_midi(0x90, sent_note, (s & 3) == 0 ? 112 : 86);
        chat.last_midi = sent_note;
    }
}

/* ---- Bode Hilbert 16 kHz Spiral Delay sample ---- */
static inline int16_t f_to_i16(float x) {
    x *= 32767.0f;
    if (x > 32767.0f) x = 32767.0f;
    if (x < -32767.0f) x = -32767.0f;
    return (int16_t)x;
}

static float spiral_next(float x) {
    /* Linearly interpolated read from 4096-sample 16 kHz circular buffer */
    float d = P.spiral_delay;
    uint32_t whole = (uint32_t)d;
    float frac = d - (float)whole;
    uint32_t i0 = (spiral.w - whole) & SPIRAL_MASK;
    uint32_t i1 = (i0 - 1u) & SPIRAL_MASK;
    float del = ((float)spiral_buf[i0] + ((float)spiral_buf[i1] - (float)spiral_buf[i0]) * frac) * (1.0f / 32767.0f);

    /* 4-stage allpass Path A (with z^-1 delay -> Q, -90 deg phase) */
    float xa = del;
    for (int k = 0; k < 4; k++) {
        float c = HILB_CA[k];
        float v = xa + c * spiral.sa2[k];
        float y = spiral.sa2[k] - c * v;
        spiral.sa2[k] = spiral.sa1[k];
        spiral.sa1[k] = v;
        xa = y;
    }
    float hq = spiral.az1;
    spiral.az1 = xa;

    /* 4-stage allpass Path B (-> I, 0 deg reference) */
    float xb = del;
    for (int k = 0; k < 4; k++) {
        float c = HILB_CB[k];
        float v = xb + c * spiral.sb2[k];
        float y = spiral.sb2[k] - c * v;
        spiral.sb2[k] = spiral.sb1[k];
        spiral.sb1[k] = v;
        xb = y;
    }
    float hi = xb;

    /* Quadrature carrier (df in -180..+180 Hz -> endless rising or falling spirals) */
    spiral.q_ph = wrap01(spiral.q_ph + P.spiral_df_inc);
    float qc = fast_cos(spiral.q_ph);
    float qs = fast_sin(spiral.q_ph);
    float shifted = hi * qc - hq * qs;

    /* Loop conditioning: ~56 Hz HPF + ~5.2 kHz LPF + softclip prevent runaway */
    float hp = 0.978f * (spiral.hp_y + shifted - spiral.hp_x);
    spiral.hp_x = shifted;
    spiral.hp_y = hp;
    spiral.lp_y += (hp - spiral.lp_y) * 0.68f;
    float fb = jt_softclip(spiral.lp_y * 1.15f);

    /* Write dry + shifted feedback back into the 16 kHz delay line */
    spiral_buf[spiral.w] = f_to_i16(jt_softclip((x + fb * P.spiral_fb) * 0.85f));
    spiral.w = (uint16_t)((spiral.w + 1u) & SPIRAL_MASK);

    return fb;
}

/* ---- audio render interrupt (64 samples = 2 ms) ---- */
static void render(int16_t *out, int n) {
    static float wet_now, wet_prev, half_in;
    static int alt;
    static uint8_t scope_w, scope_trig, scope_div;
    static float scope_prev;

    /* 1) Block-rate envelopes and modulation LFO (500 Hz) */
    float lfo_val = 0.0f;
    if (V.active) {
        /* Amplitude envelope */
        if (V.stage == 1) {
            V.amp_env += (1.15f - V.amp_env) * V.amp_atk;
            if (V.amp_env >= 1.0f) { V.amp_env = 1.0f; V.stage = 2; }
        } else if (V.stage == 2) {
            if (V.held) {
                V.amp_env += (V.sustain - V.amp_env) * (1.0f - V.amp_dec);
            } else {
                V.amp_env *= V.amp_dec;
                if (V.amp_env < 0.0008f && V.engine != ENG_LASER) {
                    V.amp_env = 0.0f;
                    V.active = 0;
                    V.stage = 0;
                } else if (V.amp_env < 0.0003f) {
                    V.amp_env = 0.0f;
                    V.active = 0;
                    V.stage = 0;
                }
            }
        } else if (V.stage == 3) {
            V.amp_env *= V.amp_rel;
            if (V.amp_env < 0.0005f) {
                V.amp_env = 0.0f;
                V.active = 0;
                V.stage = 0;
            }
        }

        /* Modulation / pitch-sweep envelope */
        V.mod_env *= V.mod_dec;
        if (V.mod_env < 0.0001f) V.mod_env = 0.0f;

        /* Mod LFO (0.5 Hz .. 38 Hz at 500 Hz block rate) */
        float lfo_hz = 0.5f + 37.5f * V.lfo_rate * V.lfo_rate;
        V.lfo_ph += lfo_hz * (1.0f / 500.0f);
        if (V.lfo_ph >= 1.0f) {
            V.lfo_ph -= 1.0f;
            V.lfo_held = fast_noise();
        }
        switch (V.lfo_wave) {
        case LW_SH:    lfo_val = V.lfo_held; break;
        case LW_SINE:  lfo_val = fast_sin(V.lfo_ph); break;
        case LW_DOWN:  lfo_val = 1.0f - 2.0f * V.lfo_ph; break;
        default: {     /* CHAOS: slewed random walk + bursts */
            V.lfo_slew += (V.lfo_held - V.lfo_slew) * 0.35f;
            lfo_val = clampf(V.lfo_slew * 1.4f, -1.0f, 1.0f);
            break;
        }
        }
        live_lfo = lfo_val;
    }

    /* 2) Block-rate per-engine coefficients */
    float lfo_m = lfo_val * V.lfo_depth;
    float pitch_lfo = (V.lfo_target == LT_PITCH || V.lfo_target == LT_BOTH) ? lfo_m * 14.0f : 0.0f;
    float filt_lfo  = (V.lfo_target == LT_FILT  || V.lfo_target == LT_BOTH) ? lfo_m * 2.2f  : 0.0f;
    float warp_eff  = clampf(V.warp + (V.lfo_target == LT_WARP ? lfo_m * 0.45f : 0.0f), 0.02f, 1.0f);

    /* Pitch sweep: negative sweep starts high & drops; positive starts low & rises */
    float sw_semi = (V.sweep < 0.0f) ? (-V.sweep * 30.0f * V.mod_env)
                                     : (V.sweep * 26.0f * (1.0f - V.mod_env) - V.sweep * 10.0f);
    float f_car = jt_note_hz(clampf(V.note + sw_semi + pitch_lfo, 20.0f, 118.0f));
    float car_inc = clampf(f_car / SR, 0.0003f, 0.42f);

    float mod_inc = 0.0f, fm_idx = 0.0f, drive = 1.0f;
    float disp_a = -0.78f, laser_fb = 0.0f, laser_imp_inc = 0.0f;
    float frog_inc = 0.0f;
    float bounce_inc = 0.0f, bounce_fm = 0.0f, bounce_am = 0.0f;
    float lfsr_inc = 0.0f, crush_inc = 0.0f;
    int lfsr_bits = 5;
    float yow_slave_inc = 0.0f, yow_drive = 1.0f;

    if (V.active) {
        switch (V.engine) {
        case ENG_DARKFM: {
            /* Sub-octave FM (fc/4) blending into sub-audio 5..42 Hz darkpsy bubbles */
            float sub_blend = clampf((V.grit - 0.25f) * (1.0f / 0.75f), 0.0f, 1.0f);
            float f_sub = 5.0f + 37.0f * (0.12f + 0.88f * V.mod_env);
            float f_m = f_car * 0.25f * (1.0f - sub_blend) + f_sub * sub_blend;
            mod_inc = clampf(f_m / SR, 0.0001f, 0.35f);
            fm_idx = (0.35f + 4.8f * warp_eff) * (0.28f + 0.72f * V.mod_env);
            drive = 1.6f + 3.2f * warp_eff;
            float fc = 220.0f * jt_exp2(clampf(4.6f * V.mod_env + filt_lfo + 1.2f * warp_eff, 0.0f, 5.4f));
            jt_svf_set(&V.svf, clampf(fc, 120.0f, 9500.0f), 0.58f + 0.32f * V.grit, SR);
            break;
        }
        case ENG_LASER: {
            /* 24-stage cascaded allpass phase disperser: negative a -> downward PEW! */
            float note_norm = clampf((V.note - 36.0f) * (1.0f / 48.0f), 0.0f, 1.0f);
            if (V.sweep >= 0.0f) {
                /* Upward reverse sci-fi dispersion */
                disp_a = clampf(0.32f + 0.54f * (1.0f - warp_eff * 0.5f) - 0.22f * V.mod_env + 0.12f * lfo_m, 0.15f, 0.88f);
            } else {
                /* Classic downward sci-fi slinky/laser chirp */
                disp_a = clampf(-0.52f - 0.40f * warp_eff + 0.18f * note_norm - 0.08f * V.mod_env + 0.10f * lfo_m, -0.935f, -0.25f);
            }
            laser_fb = clampf(0.12f + 0.72f * V.grit, 0.0f, 0.85f);
            if (V.held) {
                float f_imp = (V.shot_idx < 0)
                    ? clampf(f_car * 0.5f, 24.0f, 420.0f)
                    : (4.5f + 26.0f * V.grit * (0.25f + 0.75f * V.mod_env));
                laser_imp_inc = f_imp / SR;
            }
            break;
        }
        case ENG_FROG: {
            /* Sub-audio 5..36 Hz pulse/saw pinging near-self-oscillating SVF */
            float f_exc = (V.shot_idx < 0)
                ? clampf(f_car * 0.25f, 8.0f, 160.0f)
                : (5.0f + 31.0f * V.grit * (0.22f + 0.78f * V.mod_env));
            frog_inc = f_exc / SR;
            float sw_curve = (V.sweep < 0.0f) ? V.mod_env : (1.0f - V.mod_env);
            float base_fc = (V.shot_idx < 0) ? f_car * 1.5f : 150.0f * jt_exp2((V.note - 40.0f) * (1.0f / 24.0f));
            float fc = base_fc * jt_exp2(clampf(4.2f * warp_eff * sw_curve + filt_lfo, -1.0f, 5.4f));
            jt_svf_set(&V.svf, clampf(fc, 90.0f, 8500.0f), 0.89f + 0.095f * V.grit, SR);
            break;
        }
        case ENG_BOUNCE: {
            /* Accelerating (3->90 Hz) or decelerating (80->3.5 Hz) bouncing-ball LFO */
            float prog_step = 0.002f / (0.18f + 1.5f * V.decay);
            V.bounce_t = clampf(V.bounce_t + prog_step, 0.0f, 1.0f);
            float b_hz;
            if (V.grit <= 0.75f) {
                b_hz = 3.0f * jt_exp2(V.bounce_t * (3.3f + 1.7f * warp_eff));
            } else {
                b_hz = 78.0f * jt_exp2(-V.bounce_t * (3.2f + 1.4f * warp_eff));
            }
            bounce_inc = clampf(b_hz / SR, 0.00008f, 0.015f);
            bounce_fm = 0.25f + 1.35f * warp_eff;
            bounce_am = clampf(V.grit * 1.25f, 0.0f, 1.0f);
            float fc = 240.0f * jt_exp2(clampf(3.8f * (1.0f - V.aux_ph) + 1.2f * V.mod_env + filt_lfo, 0.0f, 5.2f));
            jt_svf_set(&V.svf, clampf(fc, 120.0f, 9000.0f), 0.62f + 0.28f * warp_eff, SR);
            break;
        }
        case ENG_ATARI: {
            /* Variable-clock 4..9 bit LFSR + aliasing X-sweep decimator */
            lfsr_bits = 4 + (int)(V.grit * 5.99f);
            if (lfsr_bits > 9) lfsr_bits = 9;
            float f_lfsr = clampf(f_car * (2.0f + 7.0f * (0.2f + 0.8f * V.mod_env)), 110.0f, 19000.0f);
            lfsr_inc = f_lfsr / SR;
            /* Opposite-direction crush clock creates classic aliasing X-sweep */
            float f_crush = clampf(1400.0f + 9800.0f * (1.0f - warp_eff * 0.72f) * (0.25f + 0.75f * (1.0f - V.mod_env)), 600.0f, 16000.0f);
            crush_inc = f_crush / SR;
            float fc = 260.0f * jt_exp2(clampf(4.6f * V.mod_env + filt_lfo, 0.0f, 5.4f));
            jt_svf_set(&V.svf, clampf(fc, 140.0f, 10000.0f), 0.70f + 0.24f * warp_eff, SR);
            break;
        }
        case ENG_YOW:
        default: {
            /* Nord Modular WaveWrapper sandwich: hard-sync -> digital SVF -> sin(drive*x) -> analog LPF */
            float ratio = 1.25f + (1.4f + 4.8f * warp_eff) * (0.18f + 0.82f * V.mod_env);
            yow_slave_inc = clampf(car_inc * ratio, 0.0005f, 0.45f);
            yow_drive = (1.5f + 7.2f * warp_eff) * 0.15915494f;  /* radians -> cycles for jt_sin */
            float sw_curve = (V.sweep < 0.0f) ? V.mod_env : (1.0f - V.mod_env);
            float fc = 210.0f * jt_exp2(clampf(4.4f * sw_curve + filt_lfo + 0.8f * V.grit, 0.0f, 5.3f));
            jt_svf_set(&V.svf, clampf(fc, 110.0f, 8800.0f), 0.62f + 0.32f * V.grit, SR);
            break;
        }
        }
    }

    /* 3) Per-sample synthesis + 16 kHz Bode Hilbert Spiral Delay (32 kHz) */
    float block_peak = 0.0f;
    float spiral_peak = 0.0f;

    for (int i = 0; i < n; i++) {
        samples++;

        /* Sample-accurate Meta-S&H Alien Chatter clock */
        if (arp_on) {
            if (--chat.step_left <= 0) {
                float swing = P.arp_chaos * 0.28f;
                float len = P.step_samples * ((chat.step & 1) ? (1.0f - swing) : (1.0f + swing));
                chat.step_left += (int32_t)len;
                if (chat.step_left < 64) chat.step_left = 64;
                chat_step();
            }
        }

        float dry = 0.0f;
        if (V.active) {
            switch (V.engine) {
            case ENG_DARKFM: {
                V.mod_ph += mod_inc;
                if (V.mod_ph >= 1.0f) V.mod_ph -= 1.0f;
                float m = fast_sin(V.mod_ph + 0.20f * V.mod_prev);
                V.mod_prev = m;
                V.car_ph += car_inc;
                if (V.car_ph >= 1.0f) V.car_ph -= 1.0f;
                float car = fast_sin(V.car_ph + fm_idx * m);
                jt_svf_next(&V.svf, car);
                float bp = V.svf.band;
                float od = jt_softclip(bp * drive);
                float hc = clampf(bp * drive * 0.85f, -0.92f, 0.92f);
                dry = (0.65f * od + 0.35f * hc) * V.amp_env * V.vel;
                break;
            }
            case ENG_LASER: {
                float exc = 0.0f;
                if (V.laser_imp > 0) {
                    exc = (V.laser_imp == 2) ? 1.85f : -1.45f;
                    V.laser_imp--;
                } else if (laser_imp_inc > 0.0f) {
                    V.aux_ph += laser_imp_inc;
                    if (V.aux_ph >= 1.0f) {
                        V.aux_ph -= 1.0f;
                        exc = 1.45f * V.amp_env;
                    }
                }
                /* 24-stage cascaded 1st-order allpass phase disperser + global feedback */
                float x = exc + V.laser_fb_z * laser_fb;
                for (int k = 0; k < DISP_STAGES; k++) {
                    float s = disp_s[k];
                    float v = x - disp_a * s;
                    x = disp_a * v + s;
                    disp_s[k] = v;
                }
                /* DC blocker + soft limit inside disperser feedback */
                float dc = x - V.laser_dc_x + 0.992f * V.laser_dc_y;
                V.laser_dc_x = x;
                V.laser_dc_y = dc;
                V.laser_fb_z = jt_softclip(dc * 0.92f);
                dry = jt_softclip(dc * 1.15f) * (0.25f + 0.75f * V.amp_env) * V.vel;
                break;
            }
            case ENG_FROG: {
                V.aux_ph += frog_inc;
                if (V.aux_ph >= 1.0f) V.aux_ph -= 1.0f;
                /* Sharp sub-audio impulse + saw tail excites near-self-oscillating SVF */
                float raw_exc = (V.aux_ph < 0.07f) ? 1.0f : (2.0f * V.aux_ph - 1.0f) * 0.22f;
                float exc = raw_exc - V.dc_x + 0.990f * V.dc_y;
                V.dc_x = raw_exc;
                V.dc_y = exc;
                jt_svf_next(&V.svf, exc * 0.42f);
                float sig = 0.68f * V.svf.band + 0.34f * V.svf.low;
                dry = jt_softclip(sig * 1.45f) * V.amp_env * V.vel;
                break;
            }
            case ENG_BOUNCE: {
                V.aux_ph += bounce_inc;
                if (V.aux_ph >= 1.0f) V.aux_ph -= 1.0f;
                float b_env = (1.0f - V.aux_ph);
                b_env *= b_env;
                float b_bi = 2.0f * b_env - 1.0f;
                float inc_mod = clampf(car_inc * (1.0f + bounce_fm * b_bi * 0.65f), 0.0004f, 0.44f);
                V.car_ph += inc_mod;
                if (V.car_ph >= 1.0f) V.car_ph -= 1.0f;
                float saw = 2.0f * V.car_ph - 1.0f;
                float s_car = 0.55f * saw + 0.45f * fast_sin(V.car_ph + 0.35f * b_bi);
                jt_svf_next(&V.svf, s_car);
                float filt = 0.65f * V.svf.band + 0.45f * V.svf.low;
                /* Gate at low bounce rates, blend bipolar ring-mod AM at audio rates */
                float vca = (1.0f - bounce_am) * (0.14f + 0.86f * b_env) + bounce_am * b_bi;
                dry = jt_softclip(filt * vca * 1.55f) * V.amp_env * V.vel;
                break;
            }
            case ENG_ATARI: {
                V.lfsr_ph += lfsr_inc;
                int steps = 0;
                while (V.lfsr_ph >= 1.0f && steps < 4) {
                    V.lfsr_ph -= 1.0f;
                    steps++;
                    uint16_t r = V.lfsr;
                    uint16_t fb;
                    switch (lfsr_bits) {
                    case 4:  fb = (uint16_t)((r ^ (r >> 1)) & 1u); r = (uint16_t)((r >> 1) | (fb << 3)); break;
                    case 5:  fb = (uint16_t)((r ^ (r >> 2)) & 1u); r = (uint16_t)((r >> 1) | (fb << 4)); break;
                    case 6:  fb = (uint16_t)((r ^ (r >> 1)) & 1u); r = (uint16_t)((r >> 1) | (fb << 5)); break;
                    case 7:  fb = (uint16_t)((r ^ (r >> 1)) & 1u); r = (uint16_t)((r >> 1) | (fb << 6)); break;
                    case 8:  fb = (uint16_t)((r ^ (r >> 2) ^ (r >> 3) ^ (r >> 4)) & 1u); r = (uint16_t)((r >> 1) | (fb << 7)); break;
                    default: fb = (uint16_t)((r ^ (r >> 4)) & 1u); r = (uint16_t)((r >> 1) | (fb << 8)); break;
                    }
                    if (r == 0) r = 0x155u;
                    V.lfsr = r;
                    V.lfsr_out = (r & 1u) ? 0.9f : -0.9f;
                }
                if (V.lfsr_ph >= 1.0f) V.lfsr_ph -= (float)(int)V.lfsr_ph;

                /* Feed LFSR + resonant ping into SVF, then ZOH aliasing X-sweep decimator */
                jt_svf_next(&V.svf, V.lfsr_out * 0.72f);
                float pre = 0.72f * V.svf.band + 0.30f * V.lfsr_out;
                V.crush_ph += crush_inc;
                if (V.crush_ph >= 1.0f) {
                    V.crush_ph -= (float)(int)V.crush_ph;
                    V.crush_hold = pre;
                }
                float sig = (1.0f - warp_eff * 0.75f) * pre + (warp_eff * 0.75f) * V.crush_hold;
                dry = jt_softclip(sig * 1.45f) * V.amp_env * V.vel;
                break;
            }
            case ENG_YOW:
            default: {
                /* Hard-sync saw -> digital resonant SVF -> sin(drive*x) wavefolder */
                V.car_ph += car_inc;
                if (V.car_ph >= 1.0f) {
                    V.car_ph -= 1.0f;
                    V.mod_ph = 0.0f;        /* hard sync reset */
                }
                V.mod_ph += yow_slave_inc;
                if (V.mod_ph >= 1.0f) V.mod_ph -= 1.0f;
                float sync_saw = 2.0f * V.mod_ph - 1.0f;
                jt_svf_next(&V.svf, sync_saw * 0.78f);
                float svf_sig = 0.68f * V.svf.band + 0.42f * V.svf.low;
                float folded = fast_sin(clampf(svf_sig * yow_drive, -6.0f, 6.0f));
                dry = jt_softclip((0.78f * folded + 0.22f * svf_sig) * 1.25f) * V.amp_env * V.vel;
                break;
            }
            }
        }

        /* 16 kHz Bode Hilbert Frequency-Shifter Spiral Delay (every 2nd sample) */
        float y;
        if (alt ^= 1) {
            half_in = dry;
            float w_interp = 0.5f * (wet_prev + wet_now);
            float aw = absf(w_interp);
            if (aw > spiral_peak) spiral_peak = aw;
            y = dry + w_interp * P.spiral_mix;
        } else {
            wet_prev = wet_now;
            wet_now = spiral_next(0.5f * (half_in + dry));
            float aw = absf(wet_prev);
            if (aw > spiral_peak) spiral_peak = aw;
            y = dry + wet_prev * P.spiral_mix;
        }

        /* Master gain + softclip: cap max DAC sample around 0.87 full scale (0.70..0.95 target) */
        y = jt_softclip(y * 1.08f);
        float ay = absf(y);
        if (ay > block_peak) block_peak = ay;
        out[i] = (int16_t)(y * 28500.0f);

        /* Zero-crossing triggered scope capture (every 2nd sample -> 4 ms window) */
        if ((++scope_div & 1u) == 0u) {
            if (!scope_trig) {
                if ((scope_prev <= 0.0f && y > 0.02f) || scope_div >= 120u) {
                    scope_trig = 1;
                    scope_w = 0;
                }
            }
            if (scope_trig) {
                int sv = (int)(y * 120.0f);
                if (sv > 120) sv = 120;
                if (sv < -120) sv = -120;
                scope_buf[scope_w++] = (int8_t)sv;
                if (scope_w >= SCOPE_LEN) {
                    scope_trig = 0;
                    scope_div = 0;
                }
            }
            scope_prev = y;
        }
    }

    /* Update visual envelopes once per block */
    if (block_peak > master_env) master_env += (block_peak - master_env) * 0.30f;
    else master_env *= 0.92f;
    if (spiral_peak > spiral_env) spiral_env += (spiral_peak - spiral_env) * 0.25f;
    else spiral_env *= 0.94f;
}

/* ---- OLED drawing helpers & Alien Visuals ---- */
static void rect_fill(int x, int y, int w, int h, bool on) {
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++)
            jt_oled_pixel(i, j, on);
}

static void rect_frame(int x, int y, int w, int h) {
    jt_oled_line(x, y, x + w - 1, y, true);
    jt_oled_line(x, y + h - 1, x + w - 1, y + h - 1, true);
    jt_oled_line(x, y, x, y + h - 1, true);
    jt_oled_line(x + w - 1, y, x + w - 1, y + h - 1, true);
}

static void draw_bar(int x, int y, int w, int h, float val, bool owned) {
    rect_frame(x, y, w, h);
    int fill = (int)(clampf(val, 0.0f, 1.0f) * (float)(w - 4) + 0.5f);
    if (owned) {
        rect_fill(x + 2, y + 2, fill, h - 4, true);
    } else {
        int cx = x + 2 + fill;
        if (cx > x + w - 3) cx = x + w - 3;
        jt_oled_line(cx, y + 1, cx, y + h - 2, true);
        if (fill > 2) jt_oled_line(x + 2, y + h / 2, cx, y + h / 2, true);
    }
}

/* 4 tiny 3x5 alien glyphs drawn as decorative accents that mutate on triggers */
static const uint8_t ALIEN_GLYPH[6][5] = {
    {0x2, 0x7, 0x2, 0x5, 0x7},              /* alien rune A */
    {0x5, 0x2, 0x7, 0x2, 0x5},              /* alien star X */
    {0x7, 0x4, 0x7, 0x1, 0x7},              /* alien Z-bolt */
    {0x2, 0x5, 0x5, 0x2, 0x7},              /* alien eye */
    {0x7, 0x5, 0x2, 0x5, 0x2},              /* alien insect */
    {0x2, 0x7, 0x5, 0x7, 0x2},              /* alien diamond */
};

static void draw_glyph(int x, int y, int id) {
    const uint8_t *g = ALIEN_GLYPH[(id & 0x7F) % 6];
    for (int r = 0; r < 5; r++)
        for (int c = 0; c < 3; c++)
            if (g[r] & (1u << (2 - c))) jt_oled_pixel(x + c, y + r, true);
}

/* Draw hovering pixel-art flying saucer / raygun emitter on left (x=0..23, y=10..30) */
static void draw_saucer(uint32_t ms, int flash, float env) {
    /* Smooth bobbing using LFO + time */
    float bob_ph = (float)(ms % 2000u) * (1.0f / 2000.0f);
    int cy = 19 + (int)(fast_sin(bob_ph) * 2.2f);
    int cx = 11 - (flash > 8 ? 1 : 0);      /* slight recoil on laser blast */

    /* Glass dome */
    jt_oled_line(cx - 3, cy - 4, cx + 3, cy - 4, true);
    jt_oled_line(cx - 5, cy - 3, cx + 5, cy - 3, true);
    jt_oled_pixel(cx - 4, cy - 2, true);
    jt_oled_pixel(cx + 4, cy - 2, true);
    /* Alien eyes inside dome blink on trigger */
    if (flash == 0 || (flash & 2)) {
        jt_oled_pixel(cx - 2, cy - 2, true);
        jt_oled_pixel(cx + 2, cy - 2, true);
    }

    /* Saucer hull rim */
    jt_oled_line(cx - 8, cy - 1, cx + 8, cy - 1, true);
    jt_oled_line(cx - 10, cy, cx + 10, cy, true);
    jt_oled_line(cx - 7, cy + 1, cx + 7, cy + 1, true);
    jt_oled_line(cx - 4, cy + 2, cx + 4, cy + 2, true);

    /* Chasing hull lights (punch holes for blinking LEDs) */
    int chase = (int)((ms / 90u) % 3u);
    for (int i = -1; i <= 1; i++) {
        if ((i + 1) == chase) jt_oled_pixel(cx + i * 4, cy, false);
    }

    /* Tractor beam / landing thrusters when audio active */
    if (env > 0.08f || flash > 0) {
        int beam_h = 3 + (int)(env * 5.0f);
        if (cy + 3 + beam_h > 31) beam_h = 31 - (cy + 3);
        for (int dy = 1; dy <= beam_h; dy++) {
            int sp = 2 + dy;
            if (((dy + (int)(ms / 60u)) & 1) == 0) {
                jt_oled_pixel(cx - sp, cy + 2 + dy, true);
                jt_oled_pixel(cx + sp, cy + 2 + dy, true);
            }
        }
    }

    /* Laser cannon nozzle blast into oscilloscope on trigger! */
    if (flash > 0) {
        int bx = cx + 11;
        jt_oled_line(bx, cy, bx + 4, cy, true);
        if (flash > 4) {
            jt_oled_line(bx + 1, cy - 2, bx + 4, cy - 1, true);
            jt_oled_line(bx + 1, cy + 2, bx + 4, cy + 1, true);
        }
    }
}

/* Draw spinning Bode Hilbert Spiral Vortex on right (center 114, 20, radius 10) */
static void draw_vortex(uint32_t ms, int df, bool on, float s_env, int flash) {
    const int vx = 114, vy = 20;
    if (!on) {
        /* Standby reticle */
        jt_oled_line(vx - 4, vy, vx + 4, vy, true);
        jt_oled_line(vx, vy - 4, vx, vy + 4, true);
        jt_oled_pixel(vx - 6, vy - 6, true);
        jt_oled_pixel(vx + 6, vy - 6, true);
        jt_oled_pixel(vx - 6, vy + 6, true);
        jt_oled_pixel(vx + 6, vy + 6, true);
        return;
    }

    /* Spin direction follows Hilbert shift sign: df > 0 spins outward/CW, df < 0 inward/CCW */
    float speed = (df == 0) ? 0.15f : ((float)df * 0.018f);
    float base_ang = wrap01((float)(ms % 10000u) * 0.001f * speed);
    float max_r = 7.5f + clampf(s_env * 4.5f + (flash > 0 ? 1.5f : 0.0f), 0.0f, 3.5f);
    float twist = (df >= 0) ? 0.075f : -0.075f;

    /* 2-arm logarithmic spiral + glowing core */
    jt_oled_pixel(vx, vy, true);
    for (int arm = 0; arm < 2; arm++) {
        float arm_off = arm * 0.5f;
        for (int step = 2; step <= 18; step++) {
            float r = (float)step * (max_r * (1.0f / 18.0f));
            float ang = wrap01(base_ang + arm_off + r * twist);
            int px = vx + (int)(fast_cos(ang) * r + (fast_cos(ang) >= 0.0f ? 0.5f : -0.5f));
            int py = vy + (int)(fast_sin(ang) * r * 0.92f + (fast_sin(ang) >= 0.0f ? 0.5f : -0.5f));
            if (px >= 100 && px <= 127 && py >= 10 && py <= 31)
                jt_oled_pixel(px, py, true);
        }
    }

    /* Orbiting spark dot when spiral feedback is hot */
    if (s_env > 0.12f || flash > 2) {
        float oa = wrap01(-base_ang * 1.8f);
        int ox = vx + (int)(fast_cos(oa) * 10.2f);
        int oy = vy + (int)(fast_sin(oa) * 9.2f);
        if (ox >= 100 && ox <= 127 && oy >= 10 && oy <= 31)
            jt_oled_pixel(ox, oy, true);
    }
}

/* Draw live alien oscilloscope + crackling laser beam in center (x=26..98, y=10..30) */
static void draw_scope(uint32_t ms, int flash, float env) {
    const int x0 = 26, w = 72, mid_y = 20;

    /* Corner bracket ticks framing the alien scope */
    jt_oled_pixel(x0, 10, true); jt_oled_pixel(x0 + 1, 10, true); jt_oled_pixel(x0, 11, true);
    jt_oled_pixel(x0 + w - 1, 10, true); jt_oled_pixel(x0 + w - 2, 10, true); jt_oled_pixel(x0 + w - 1, 11, true);
    jt_oled_pixel(x0, 31, true); jt_oled_pixel(x0 + 1, 31, true); jt_oled_pixel(x0, 30, true);
    jt_oled_pixel(x0 + w - 1, 31, true); jt_oled_pixel(x0 + w - 2, 31, true); jt_oled_pixel(x0 + w - 1, 30, true);

    /* Subtle mutated alien glyph accent in top-left corner of scope */
    draw_glyph(x0 + 2, 11, (int)trig_count + (int)(ms / 1800u));

    /* Find peak of scope buffer for lively auto-gain when quiet */
    int max_s = 12;
    for (int i = 0; i < SCOPE_LEN; i++) {
        int a = scope_buf[i];
        if (a < 0) a = -a;
        if (a > max_s) max_s = a;
    }

    if (env < 0.015f && flash == 0) {
        /* Idle alien heartbeat scanline */
        for (int i = 0; i < w; i += 2) {
            float p = wrap01((float)i * 0.04f + (float)(ms % 1500u) * (1.0f / 1500.0f));
            int dy = (int)(fast_sin(p) * 1.6f);
            jt_oled_pixel(x0 + i, mid_y + dy, true);
        }
        return;
    }

    float scale = 10.0f / (float)max_s;
    if (scale > 0.35f) scale = 0.35f;
    if (scale < 0.085f) scale = 0.085f;

    int prev_y = mid_y;
    for (int i = 0; i < SCOPE_LEN; i++) {
        int px = x0 + 4 + i;
        int sv = scope_buf[i];
        int py = mid_y - (int)((float)sv * scale);
        if (py < 10) py = 10;
        if (py > 31) py = 31;
        if (i == 0) jt_oled_pixel(px, py, true);
        else jt_oled_line(px - 1, prev_y, px, py, true);
        prev_y = py;

        /* Bright plasma beam sparks during laser flash */
        if (flash > 6 && ((i + (int)ms) & 7) == 0) {
            int sy = mid_y + (((i * 5 + flash) & 7) - 3);
            if (sy >= 10 && sy <= 31) jt_oled_pixel(px, sy, true);
        }
    }

    /* Direct crackling laser bolt connecting saucer -> scope -> vortex on hit */
    if (flash > 9) {
        jt_oled_line(x0 - 2, mid_y, x0 + 5, mid_y, true);
        jt_oled_line(x0 + w - 4, mid_y, x0 + w + 2, mid_y, true);
    }
}

static void draw_play(uint32_t ms, const char *toast, const char *shot_name, bool show_shot) {
    char buf[18], *p, *end = buf + sizeof buf - 1;

    /* Top bar (y = 0..7): engine/shot left, Hilbert shift mid, mode/chatter right */
    if (toast) {
        jt_oled_text(0, 0, toast);
    } else {
        if (show_shot && shot_name) {
            p = append_str(buf, shot_name, end);
            jt_oled_text(0, 0, buf);
        } else {
            jt_oled_text(0, 0, ENG_NAME[cfg.engine]);
        }

        /* Spiral shift readout at x = 52 */
        p = buf;
        if (!cfg.spiral_on) {
            append_str(p, "DRY", end);
        } else {
            if (cfg.spiral_df > 0) p = append_str(p, "+", end);
            p = append_int(p, cfg.spiral_df, end);
            append_str(p, "H", end);
        }
        jt_oled_text(52, 0, buf);

        /* Right badge at x = 104 */
        if (arp_on) jt_oled_text(104, 0, "CHT");
        else if (drone_key >= 0) jt_oled_text(104, 0, "DRN");
        else jt_oled_text(104, 0, cfg.goa_mode ? "GOA" : "SHT");
    }

    /* Alien dotted horizon divider at y = 8 */
    for (int x = 0; x < 128; x++) {
        if (x < 98 || (x & 1) == 0) jt_oled_pixel(x, 8, true);
    }

    /* 3 kinetic alien viewport sections */
    int fl = (int)trig_flash;
    draw_saucer(ms, fl, master_env);
    draw_scope(ms, fl, master_env);
    draw_vortex(ms, cfg.spiral_df, cfg.spiral_on != 0, spiral_env, fl);
}

static void draw_modifier(int mod, const int owns[2], int save_pct) {
    char line[20], *p, *end = line + sizeof line - 1;

    if (save_pct >= 0) {
        jt_oled_text(0, 0, "SAVE TO EEPROM");
        draw_bar(0, 12, 128, 10, (float)save_pct * 0.01f, true);
        jt_oled_text(0, 24, "HOLD TO CONFIRM");
        return;
    }

    switch (mod) {
    case BTN_OSC:
        p = append_str(line, "ENG: ", end);
        append_str(p, ENG_NAME[cfg.engine], end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 11, "WARP");
        draw_bar(42, 11, 86, 7, cfg.warp, owns[0] != 0);
        jt_oled_text(0, 21, "GRIT");
        draw_bar(42, 21, 86, 7, cfg.grit, owns[1] != 0);
        break;
    case BTN_LFO:
        p = append_str(line, "LFO ", end);
        p = append_str(p, LFO_WNAME[cfg.lfo_wave], end);
        p = append_str(p, " ", end);
        append_str(p, LFO_TNAME[cfg.lfo_target], end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 11, "RATE");
        draw_bar(42, 11, 86, 7, cfg.lfo_rate, owns[0] != 0);
        jt_oled_text(0, 21, "DPTH");
        draw_bar(42, 21, 86, 7, cfg.lfo_depth, owns[1] != 0);
        break;
    case BTN_FILTER:
        p = append_str(line, "SPIRAL ", end);
        if (!cfg.spiral_on) append_str(p, "OFF", end);
        else {
            if (cfg.spiral_df > 0) p = append_str(p, "+", end);
            p = append_int(p, cfg.spiral_df, end);
            append_str(p, "Hz", end);
        }
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 11, "MIX");
        draw_bar(42, 11, 86, 7, cfg.spiral_mix, owns[0] != 0);
        jt_oled_text(0, 21, "FDBK");
        draw_bar(42, 21, 86, 7, cfg.spiral_fb, owns[1] != 0);
        break;
    case BTN_AMP:
        p = append_str(line, "ENV ", end);
        p = append_str(p, cfg.sweep_up ? "UP " : "DN ", end);
        p = append_str(p, "OCT ", end);
        if (cfg.octave > 0) p = append_str(p, "+", end);
        append_int(p, cfg.octave, end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 11, "DCAY");
        draw_bar(42, 11, 86, 7, cfg.decay, owns[0] != 0);
        jt_oled_text(0, 21, "SWP");
        draw_bar(42, 21, 86, 7, cfg.sweep, owns[1] != 0);
        break;
    case BTN_ARP:
        p = append_str(line, "CHT ", end);
        p = append_str(p, CHAT_NAME[cfg.chat_style], end);
        p = append_str(p, " ", end);
        append_int(p, cfg.bpm, end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 11, "DENS");
        draw_bar(42, 11, 86, 7, cfg.arp_dense, owns[0] != 0);
        jt_oled_text(0, 21, "CHOS");
        draw_bar(42, 21, 86, 7, cfg.arp_chaos, owns[1] != 0);
        break;
    default:
        p = append_str(line, cfg.goa_mode ? "GOA " : "SHT ", end);
        p = append_str(p, "MIDI:", end);
        append_str(p, cfg.midi_out ? "ON" : "OF", end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 11, "TIME");
        draw_bar(42, 11, 86, 7, cfg.spiral_time, owns[0] != 0);
        jt_oled_text(0, 21, "AFEV");
        draw_bar(42, 21, 86, 7, cfg.env_to_af, owns[1] != 0);
        break;
    }
}

/* ---- debounced buttons (bit 0..5 = OSC..SETTINGS, bit 6 = SELECT) ---- */
static uint8_t read_buttons(void) {
    static uint8_t state, count[7];
    uint8_t k = jt_keys_raw(0), raw = 0;
    if (jt_button_osc()) raw |= 1;
    if (k & JT_KEY_LFO) raw |= 2;
    if (k & JT_KEY_FILTER) raw |= 4;
    if (k & JT_KEY_AMP) raw |= 8;
    if (k & JT_KEY_ARP) raw |= 16;
    if (jt_button_settings()) raw |= 32;
    if (k & JT_KEY_SELECT) raw |= 64;
    for (int i = 0; i < 7; i++) {
        bool on = (raw >> i & 1) != 0, was = (state >> i & 1) != 0;
        if (on == was) count[i] = 0;
        else if (++count[i] >= (on ? 2 : 4)) { state ^= (uint8_t)(1u << i); count[i] = 0; }
    }
    return state;
}

/* Per-key debouncer: 2 consecutive hits to press, 3 empty reads to release */
static uint16_t debounce_keys(uint16_t raw) {
    static uint16_t stable;
    static uint8_t cnt[16];
    for (int k = 0; k < 16; k++) {
        uint16_t b = JT_KEYBOARD_BIT(k);
        bool on = (raw & b) != 0, was = (stable & b) != 0;
        if (on == was) cnt[k] = 0;
        else if (++cnt[k] >= (on ? 2 : 3)) { stable ^= b; cnt[k] = 0; }
    }
    return stable;
}

static void apply_engine_defaults(int e) {
    cfg.engine = (uint8_t)e;
    cfg.warp = ENG_DEF[e][0];
    cfg.grit = ENG_DEF[e][1];
    cfg.decay = ENG_DEF[e][2];
    cfg.sweep = ENG_DEF[e][3];
    sync_params();
}

int main(void) {
    uint8_t btn_held = 0, leds = 0xFF, ev[4];
    uint16_t touched = 0;
    static uint8_t key_midi_note[16];
    int32_t enc_last;
    int anchor[2], owns[2] = {0, 0};
    float filter_knob[2] = {0.92f, 0.14f};  /* open analog filter on boot so never silent */
    int last_mod = -1, active_btn = -1;
    uint32_t btn_down_ms = 0;
    bool btn_acted = false;
    bool sel_down = false, sel_acted = false;
    uint32_t sel_down_ms = 0;
    bool saving = false;
    uint32_t save_since = 0;
    uint32_t polled = 0;
    uint32_t toast_until = 0, shot_until = 0;
    static char toast_buf[18];
    const char *last_shot_name = 0;
    bool seeded = false;

    jt_init();
    jt_store_load(STORE_AT, STORE_TAG, &cfg, sizeof cfg);
    /* Sanity-clamp loaded settings */
    if (cfg.engine >= ENGINES) cfg.engine = ENG_DARKFM;
    if (cfg.goa_mode > 1) cfg.goa_mode = 0;
    if (cfg.lfo_wave >= LFO_WAVES) cfg.lfo_wave = LW_SH;
    if (cfg.lfo_target >= LFO_TARGETS) cfg.lfo_target = LT_BOTH;
    if (cfg.chat_style >= CHAT_STYLES) cfg.chat_style = CH_DARK;
    if (cfg.bpm < 90 || cfg.bpm > 190) cfg.bpm = 142;
    if (cfg.octave < -1 || cfg.octave > 1) cfg.octave = 0;
    if (cfg.spiral_df < -180 || cfg.spiral_df > 180) cfg.spiral_df = 42;

    sync_params();
    jt_filter(920, 140);
    jt_audio_init(render);
    jt_usb_init();

    /* Settle startup inputs so bogus first readings are ignored */
    for (int i = 0; i < 6; i++) { btn_held = read_buttons(); jt_delay_ms(8); }
    enc_last = jt_encoder();
    anchor[0] = jt_pot(JT_ADC_CUTOFF);
    anchor[1] = jt_pot(JT_ADC_RESONANCE);

    for (;;) {
        jt_delay_ms(4);
        uint32_t ms = samples / 32u;

        /* Drain outgoing MIDI notes from Meta-S&H chatter */
        while (midi_q_r != midi_q_w) {
            uint8_t r = midi_q_r;
            jt_midi_send(midi_q[r].status, midi_q[r].d1, midi_q[r].d2);
            midi_q_r = (uint8_t)((r + 1u) & (MIDI_Q_LEN - 1u));
        }

        /* Incoming MIDI (USB or JT-4000M DIN socket) */
        while (jt_midi_get(ev)) {
            int kind = ev[0] & 0x0F;
            uint8_t d1 = ev[2], d2 = ev[3];
            if (kind == 9 && d2 > 0) {
                float vel = (float)d2 * (1.0f / 127.0f);
                jt_irq_off();
                trigger_goa_note((float)d1, vel, true);
                jt_irq_on();
                last_shot_name = 0;
            } else if (kind == 8 || (kind == 9 && d2 == 0)) {
                jt_irq_off();
                if (V.active && V.midi_note == d1 && drone_key < 0) {
                    V.held = 0;
                    V.stage = 3;
                }
                jt_irq_on();
            } else if (kind == 0xB) {
                /* CC 74 = analog cutoff, CC 71 = resonance, CC 1 = spiral shift, CC 123 = kill */
                if (d1 == 74) filter_knob[0] = (float)d2 * (1.0f / 127.0f);
                else if (d1 == 71) filter_knob[1] = (float)d2 * (1.0f / 127.0f);
                else if (d1 == 1) {
                    cfg.spiral_df = (int16_t)(((int)d2 - 64) * 3);
                    if (cfg.spiral_df < -180) cfg.spiral_df = -180;
                    if (cfg.spiral_df > 180) cfg.spiral_df = 180;
                    sync_params();
                } else if (d1 == 123) {
                    zap_kill();
                }
            }
        }

        /* Poll controls every ~8 ms (256 audio samples) */
        if (samples - polled >= 256u) {
            polled = samples;
            if (trig_flash > 0) trig_flash--;

            uint8_t now = read_buttons();
            uint8_t pressed = (uint8_t)(now & ~btn_held);
            uint8_t released = (uint8_t)(btn_held & ~now);
            btn_held = now;
            bool escape = (now & 1) && (now & 32);

            uint16_t stable = debounce_keys(jt_keyboard());
            uint16_t down = (uint16_t)(stable & ~touched);
            uint16_t up = (uint16_t)(touched & ~stable);
            touched = stable;

            if (!seeded && (down || pressed)) {
                rng_state ^= samples ^ ((uint32_t)jt_pot(JT_ADC_CUTOFF) << 12) ^ jt_pot(JT_ADC_RESONANCE);
                if (!rng_state) rng_state = 0x5A9B3C7Du;
                seeded = true;
            }

            /* Modifier button tap vs hold */
            if (!escape) {
                for (int b = 0; b < BTNS; b++) {
                    if (pressed & (1u << b)) {
                        active_btn = b;
                        btn_down_ms = ms;
                        btn_acted = false;
                    }
                    if ((released & (1u << b)) && active_btn == b) {
                        if (!btn_acted && ms - btn_down_ms < 400u) {
                            char *tp = toast_buf, *te = toast_buf + sizeof toast_buf - 1;
                            switch (b) {
                            case BTN_OSC:
                                apply_engine_defaults((cfg.engine + 1) % ENGINES);
                                tp = append_str(tp, "ENG: ", te);
                                append_str(tp, ENG_NAME[cfg.engine], te);
                                break;
                            case BTN_LFO:
                                cfg.lfo_wave = (uint8_t)((cfg.lfo_wave + 1) % LFO_WAVES);
                                sync_params();
                                tp = append_str(tp, "LFO: ", te);
                                append_str(tp, LFO_WNAME[cfg.lfo_wave], te);
                                break;
                            case BTN_FILTER:
                                cfg.spiral_on = !cfg.spiral_on;
                                sync_params();
                                append_str(tp, cfg.spiral_on ? "SPIRAL ON" : "SPIRAL BYPASS", te);
                                break;
                            case BTN_AMP:
                                cfg.sweep_up = !cfg.sweep_up;
                                sync_params();
                                append_str(tp, cfg.sweep_up ? "SWEEP: RISER" : "SWEEP: ZAP DN", te);
                                break;
                            case BTN_ARP:
                                arp_on = !arp_on;
                                if (arp_on) {
                                    jt_irq_off();
                                    chat.step = 0;
                                    chat.step_left = 0;
                                    jt_irq_on();
                                } else if (chat.last_midi) {
                                    jt_midi_send(0x80, chat.last_midi, 0);
                                    chat.last_midi = 0;
                                }
                                tp = append_str(tp, arp_on ? "CHAT: " : "CHATTER OFF", te);
                                if (arp_on) append_str(tp, CHAT_NAME[cfg.chat_style], te);
                                break;
                            case BTN_SETTINGS:
                                cfg.goa_mode = !cfg.goa_mode;
                                sync_params();
                                append_str(tp, cfg.goa_mode ? "MODE: GOA HIJAZ" : "MODE: 16 SHOTS", te);
                                break;
                            }
                            toast_until = ms + 750u;
                        }
                        active_btn = -1;
                        saving = false;
                    }
                }
            } else {
                active_btn = -1;
                saving = false;
            }

            int mod = (active_btn >= 0 && (now & (1u << active_btn))) ? active_btn : -1;

            /* SELECT press: tap = zap-kill; hold + key = latch drone; SETTINGS + hold SELECT = save */
            if (pressed & 64) {
                if (mod == BTN_SETTINGS) {
                    saving = true;
                    save_since = ms;
                    btn_acted = true;
                } else if (mod < 0) {
                    sel_down = true;
                    sel_acted = false;
                    sel_down_ms = ms;
                }
            }
            if (released & 64) {
                if (sel_down && !sel_acted && ms - sel_down_ms < 450u) {
                    zap_kill();
                    append_str(toast_buf, "ZAP KILL", toast_buf + sizeof toast_buf - 1);
                    toast_until = ms + 450u;
                }
                sel_down = false;
                saving = false;
            }

            /* 1-second EEPROM save countdown */
            if (saving) {
                if (mod != BTN_SETTINGS || !(now & 64)) {
                    saving = false;
                } else if (ms - save_since >= SAVE_HOLD_MS) {
                    bool ok = jt_store_save(STORE_AT, STORE_TAG, &cfg, sizeof cfg);
                    append_str(toast_buf, ok ? "ZAPBOX SAVED" : "SAVE FAILED", toast_buf + sizeof toast_buf - 1);
                    toast_until = ms + 900u;
                    saving = false;
                }
            }

            /* SELECT encoder turn (8 counts per click, keep remainder) */
            int steps = (int)((jt_encoder() - enc_last) / 8);
            if (steps) {
                enc_last += steps * 8;
                if (mod < 0 || mod == BTN_FILTER) {
                    if (mod == BTN_FILTER) btn_acted = true;
                    int df = (int)cfg.spiral_df + steps * 6;
                    if (df < -180) df = -180;
                    if (df > 180) df = 180;
                    cfg.spiral_df = (int16_t)df;
                    sync_params();
                } else {
                    btn_acted = true;
                    switch (mod) {
                    case BTN_OSC:
                        apply_engine_defaults(((int)cfg.engine + steps % ENGINES + ENGINES) % ENGINES);
                        break;
                    case BTN_LFO:
                        cfg.lfo_target = (uint8_t)(((int)cfg.lfo_target + steps % LFO_TARGETS + LFO_TARGETS) % LFO_TARGETS);
                        sync_params();
                        break;
                    case BTN_AMP: {
                        int oct = cfg.octave + steps;
                        cfg.octave = (int8_t)(oct < -1 ? -1 : oct > 1 ? 1 : oct);
                        sync_params();
                        break;
                    }
                    case BTN_ARP: {
                        int bpm = (int)cfg.bpm + steps * 2;
                        cfg.bpm = (uint8_t)(bpm < 90 ? 90 : bpm > 190 ? 190 : bpm);
                        sync_params();
                        break;
                    }
                    case BTN_SETTINGS:
                        cfg.midi_out = !cfg.midi_out;
                        sync_params();
                        break;
                    default:
                        break;
                    }
                }
            }

            /* Knobs with takeover (90/4095 threshold) on page/modifier change */
            if (mod != last_mod) {
                last_mod = mod;
                anchor[0] = jt_pot(JT_ADC_CUTOFF);
                anchor[1] = jt_pot(JT_ADC_RESONANCE);
                owns[0] = owns[1] = 0;
            }
            bool params_dirty = false;
            for (int i = 0; i < 2; i++) {
                int raw = jt_pot(i == 0 ? JT_ADC_CUTOFF : JT_ADC_RESONANCE);
                int d = raw - anchor[i];
                if (!owns[i] && (d > 90 || d < -90)) owns[i] = 1;
                if (!owns[i]) continue;
                float v = raw >= 4000 ? 1.0f : (float)raw * (1.0f / 4000.0f);
                if (mod < 0) {
                    filter_knob[i] = v;
                } else {
                    btn_acted = true;
                    params_dirty = true;
                    switch (mod) {
                    case BTN_OSC:      if (i == 0) cfg.warp = v; else cfg.grit = v; break;
                    case BTN_LFO:      if (i == 0) cfg.lfo_rate = v; else cfg.lfo_depth = v; break;
                    case BTN_FILTER:   if (i == 0) cfg.spiral_mix = v; else cfg.spiral_fb = v; break;
                    case BTN_AMP:      if (i == 0) cfg.decay = v; else cfg.sweep = v; break;
                    case BTN_ARP:      if (i == 0) cfg.arp_dense = v; else cfg.arp_chaos = v; break;
                    case BTN_SETTINGS: if (i == 0) cfg.spiral_time = v; else cfg.env_to_af = v; break;
                    }
                }
            }
            if (params_dirty) sync_params();

            /* Real analog filter: base cutoff + optional envelope follow, full 0..1000 resonance */
            float cut = clampf(filter_knob[0] * (1.0f - 0.35f * cfg.env_to_af)
                               + cfg.env_to_af * 0.45f * master_env, 0.0f, 1.0f);
            jt_filter((uint16_t)(cut * 1000.0f), (uint16_t)(filter_knob[1] * 1000.0f));

            /* Touch keys: modifier selection, drone latch, or live FX / Goa playing */
            if (mod >= 0) {
                int k = jt_keyboard_lowest(down);
                if (k >= 0) {
                    btn_acted = true;
                    if (mod == BTN_OSC && k < ENGINES) {
                        apply_engine_defaults(k);
                    } else if (mod == BTN_LFO && k < LFO_WAVES) {
                        cfg.lfo_wave = (uint8_t)k;
                        sync_params();
                    } else if (mod == BTN_FILTER && k < 8) {
                        cfg.spiral_time = (float)k * (1.0f / 7.0f);
                        cfg.spiral_on = 1;
                        sync_params();
                    } else if (mod == BTN_ARP && k < CHAT_STYLES) {
                        cfg.chat_style = (uint8_t)k;
                        sync_params();
                    }
                }
            } else if (sel_down && down) {
                int k = jt_keyboard_lowest(down);
                if (k >= 0) {
                    sel_acted = true;
                    if (drone_key == k) {
                        drone_key = -1;
                        jt_irq_off();
                        V.held = 0;
                        V.stage = 3;
                        jt_irq_on();
                    } else {
                        drone_key = (int8_t)k;
                        jt_irq_off();
                        if (cfg.goa_mode) trigger_goa_note((float)goa_key_note(k, cfg.octave), 0.92f, true);
                        else trigger_shot(k, true);
                        jt_irq_on();
                        if (!cfg.goa_mode) { last_shot_name = SHOTS[k].name; shot_until = ms + 900u; }
                    }
                }
            } else {
                /* Live key triggers */
                for (int k = 0; k < 16; k++) {
                    uint16_t b = JT_KEYBOARD_BIT(k);
                    if (down & b) {
                        uint8_t mn;
                        drone_key = -1;
                        jt_irq_off();
                        if (cfg.goa_mode) {
                            mn = goa_key_note(k, cfg.octave);
                            trigger_goa_note((float)mn, 0.94f, true);
                            last_shot_name = 0;
                        } else {
                            trigger_shot(k, true);
                            mn = V.midi_note;
                            last_shot_name = SHOTS[k].name;
                            shot_until = ms + 650u;
                        }
                        jt_irq_on();
                        key_midi_note[k] = mn;
                        if (cfg.midi_out) jt_midi_send(0x90, mn, 108);
                    }
                    if (up & b) {
                        if (cfg.midi_out && key_midi_note[k]) {
                            jt_midi_send(0x80, key_midi_note[k], 0);
                            key_midi_note[k] = 0;
                        }
                    }
                }
                /* Release held voice once all touch keys are lifted (unless drone latched) */
                if (!stable && up && drone_key < 0) {
                    jt_irq_off();
                    if (V.active && V.held) {
                        V.held = 0;
                        V.stage = 3;
                    }
                    jt_irq_on();
                }
            }

            /* Update shot badge when Meta-S&H chatter fires shots */
            if (arp_on && !cfg.goa_mode && V.shot_idx >= 0 && trig_flash >= 14) {
                last_shot_name = SHOTS[V.shot_idx & 15].name;
                shot_until = ms + 400u;
            }

            /* Button lights */
            uint8_t want = 0;
            if (mod >= 0) {
                want = (uint8_t)(1u << mod);
            } else {
                if (trig_flash > 10) want |= JT_LED_OSC;
                if (live_lfo > 0.25f && V.active) want |= JT_LED_LFO;
                if (cfg.spiral_on) want |= JT_LED_FILTER;
                if (cfg.sweep_up) want |= JT_LED_AMP;
                if (arp_on && !arp_beat_flash) want |= JT_LED_ARP;
                arp_beat_flash = 0;
                if (cfg.goa_mode) want |= JT_LED_SETTINGS;
            }
            if (want != leds) { leds = want; jt_leds(leds); }

            /* Draw 128x32 OLED */
            jt_oled_clear();
            if (mod >= 0) {
                int pct = saving ? (int)((ms - save_since) * 100u / SAVE_HOLD_MS) : -1;
                draw_modifier(mod, owns, pct);
            } else {
                const char *toast = (ms < toast_until) ? toast_buf : 0;
                draw_play(ms, toast, last_shot_name, ms < shot_until);
            }
            jt_oled_flush();
        }
    }
}
