/* Override: pocket DestroyFX Buffer Override, "I Wish" micro-loop freezer,
 * Geometer waveform polygonizer, and Bode Hilbert spiral glitch deck.
 *
 * Six internal psy/goa source grooves continuously feed a 4096-sample (32 kHz)
 * live FSU ring buffer. Touch keys either fire 16 live dBlue-Glitch performance
 * pads (GLITCH mode) or freeze and play pitch-quantized micro-loops straight
 * out of the live audio stream (IWISH mode, plus USB / DIN MIDI input).
 *
 *   touch keys (GLITCH) 0..3: Buffer Override (/2, /4, /8, /16)
 *                       4..5: Micro-Stutter / Ratchet (1/32, 1/64)
 *                       6..7: Tape-Stop (slow, fast)
 *                       8..9: Reverse (-1x, -0.5x)
 *                       10..11: Geometer (polygonizer, bit-fold shard)
 *                       12..13: Hilbert Spiral (+75 Hz up, -75 Hz down)
 *                       14..15: Laser Disperse (allpass smear, pitch-drop scrub)
 *   touch keys (IWISH)  pitch-quantized micro-loop freeze (B2..D4 + octave)
 *   SELECT turn         live Buffer Divisor / freeze scrub offset
 *   SELECT tap          PLAY / PAUSE internal source (frozen buffer stays live)
 *   CUTOFF, RESONANCE   hardware analog filter, once moved (full resonance range)
 *
 *   OSC      tap: next source (ACID, FMGRID, BREAK, ALIEN, DRONE, NOISE)
 *            hold + key 1..6: pick source | knobs: Source Tone, Source Drive
 *   LFO      tap: toggle Buffer Override Divisor LFO on / off
 *            hold + knobs: Forced Buffer Size, Divisor | SELECT: Smooth/Crossfade
 *   FILTER   tap: toggle Hilbert Spiral Feedback on / off
 *            hold + knobs: Shift Freq (-150..+150 Hz), Feedback | SELECT: Geometer Grit
 *   AMP      tap: toggle Overdrive / Grit (I WISH bite) on / off
 *            hold + knobs: Wet/Dry Glitch Mix, Overdrive | SELECT: Octave (-1..+1)
 *   ARP      tap: toggle 16-step Auto-Glitch Sequencer on / off
 *            hold + knobs: Glitch Density, Swing | SELECT: BPM (90..175)
 *            hold + key 1..16: cycle that step's glitch FX slot
 *   SETTINGS tap: toggle GLITCH pads vs IWISH pitch-freezer
 *            hold + hold SELECT (1 s): save settings to EEPROM
 *
 * Incoming USB MIDI or JT-4000M DIN MIDI Note-On triggers IWISH pitch-quantized
 * micro-looping at that exact note; CC 74 controls cutoff and CC 71 resonance.
 */
#include "jt4000.h"
#include "jt_dsp.h"

#define SR          ((float)JT_SAMPLE_RATE)
#define FX_SR       16000.0f
#define FSU_LEN     4096                    /* 128 ms @ 32 kHz (8 KiB) */
#define FSU_MASK    (FSU_LEN - 1)
#define HILB_LEN    2048                    /* 128 ms @ 16 kHz (4 KiB) */
#define HILB_MASK   (HILB_LEN - 1)
#define DISP_STAGES 24                      /* 24-stage cascaded allpass laser disperser */
#define SCOPE_LEN   128
#define STORE_AT    0x0800
#define STORE_TAG   JT_TAG('O', 'V', 'R', 'D')
#define SAVE_HOLD_MS 1000u

enum { BTN_OSC, BTN_LFO, BTN_FILTER, BTN_AMP, BTN_ARP, BTN_SETTINGS, BTNS };
enum { SRC_ACID, SRC_FMGRID, SRC_BREAK, SRC_ALIEN, SRC_DRONE, SRC_NOISE, SOURCES };
enum { MODE_GLITCH, MODE_IWISH };

/* Auto-glitch step FX slots */
enum {
    GSLOT_DRY = 0,
    GSLOT_BO2,
    GSLOT_BO4,
    GSLOT_BO8,
    GSLOT_BO16,
    GSLOT_STUT,
    GSLOT_TAPE,
    GSLOT_REV,
    GSLOT_GEOM,
    GSLOT_SPIRAL_UP,
    GSLOT_SPIRAL_DN,
    GSLOT_DISP,
    GSLOTS
};

static const char *const SRC_NAME[SOURCES] = {"ACID", "FMGRID", "BREAK", "ALIEN", "DRONE", "NOISE"};
static const char *const NOTE_NAME[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

static const char *const PAD_LABEL[16] = {
    "OVERRD /2",  "OVERRD /4",  "OVERRD /8",  "OVERRD/16",
    "STUT 1/32",  "STUT 1/64",  "TAPE SLOW",  "TAPE FAST",
    "REV -1.0X",  "REV -0.5X",  "GEOMETR",    "GEOM FOLD",
    "SPIRAL +",   "SPIRAL -",   "DISPERSE",   "LASER DRP",
};

static const uint8_t GSLOT_TO_PAD[GSLOTS] = {
    0, 0, 1, 2, 3, 4, 7, 8, 10, 12, 13, 14
};

/* Goa / Phrygian Dominant 16-step acid pattern (MIDI notes around E2..E3) */
static const uint8_t ACID_NOTE[16] = {
    40, 40, 52, 41, 40, 44, 47, 40,
    40, 52, 48, 47, 44, 41, 40, 47,
};
static const uint8_t ACID_ACC[16] = {
    1, 0, 1, 0, 0, 1, 0, 0,
    1, 0, 1, 0, 1, 0, 0, 1,
};

/* Darkpsy FM grid notes */
static const uint8_t FM_NOTE[16] = {
    38, 38, 41, 38, 45, 38, 44, 41,
    38, 50, 38, 44, 41, 38, 45, 39,
};

/* Alien chatter formant & pitch table */
static const uint8_t ALIEN_NOTE[16] = {
    55, 67, 48, 72, 60, 51, 75, 58,
    63, 46, 70, 53, 66, 79, 50, 62,
};

/* ---- persistent settings (saved to EEPROM) ---- */
typedef struct {
    uint8_t source;
    uint8_t mode;                           /* MODE_GLITCH or MODE_IWISH */
    uint8_t bo_lfo_on;                      /* LFO tap: Buffer Override divisor LFO */
    uint8_t spiral_on;                      /* FILTER tap: global Hilbert spiral feedback */
    uint8_t grit_on;                        /* AMP tap: Overdrive / I WISH bite */
    uint8_t arp_on;                         /* ARP tap: 16-step Auto-Glitch sequencer */
    uint8_t bpm;                            /* 90..175 */
    int8_t octave;                          /* -1..+1 for IWISH */
    float src_tone, src_drive;              /* OSC knobs */
    float bo_size, bo_div, bo_smooth;       /* LFO knobs + SELECT */
    float shift_norm, spiral_fb, geom_grit; /* FILTER knobs + SELECT */
    float wet_mix, drive_amt;               /* AMP knobs */
    float arp_density, swing;               /* ARP knobs */
    uint8_t seq[16];                        /* 16-step editable glitch timeline */
} cfg_t;

static cfg_t cfg = {
    .source = SRC_ACID,
    .mode = MODE_GLITCH,
    .bo_lfo_on = 1,
    .spiral_on = 0,
    .grit_on = 1,
    .arp_on = 0,
    .bpm = 138,
    .octave = 0,
    .src_tone = 0.62f,
    .src_drive = 0.55f,
    .bo_size = 0.52f,
    .bo_div = 0.42f,
    .bo_smooth = 0.25f,
    .shift_norm = 0.72f,                    /* ~ +66 Hz default shift */
    .spiral_fb = 0.62f,
    .geom_grit = 0.45f,
    .wet_mix = 0.92f,
    .drive_amt = 0.55f,
    .arp_density = 0.65f,
    .swing = 0.08f,
    .seq = {
        GSLOT_DRY, GSLOT_DRY, GSLOT_BO4, GSLOT_DRY,
        GSLOT_DRY, GSLOT_GEOM, GSLOT_DRY, GSLOT_STUT,
        GSLOT_DRY, GSLOT_REV, GSLOT_DRY, GSLOT_BO8,
        GSLOT_DRY, GSLOT_SPIRAL_UP, GSLOT_DISP, GSLOT_TAPE,
    },
};

/* ---- helpers (no C stdlib) ---- */
static inline float clampf(float x, float lo, float hi) {
    return x < lo ? lo : x > hi ? hi : x;
}

static inline float absf(float x) {
    return x < 0.0f ? -x : x;
}

static inline float wrap01(float p) {
    if (p >= 1.0f || p < 0.0f) {
        int i = (int)p;
        p -= (float)i;
        if (p < 0.0f) p += 1.0f;
        if (p >= 1.0f) p = 0.0f;
    }
    return p;
}

static inline int16_t float_to_i16(float x) {
    x *= 32767.0f;
    if (x > 32767.0f) x = 32767.0f;
    if (x < -32767.0f) x = -32767.0f;
    return (int16_t)x;
}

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

/* ---- audio buffers (12 KiB total buffer RAM) ---- */
static int16_t fsu_buf[FSU_LEN];            /* 8 KiB live 32 kHz FSU ring buffer */
static int16_t hilb_buf[HILB_LEN];          /* 4 KiB 16 kHz Hilbert spiral delay */
static int16_t scope_buf[SCOPE_LEN];        /* 256 B OLED Geometer scope snapshot */

/* ---- shared state between main loop and render() ---- */
static volatile uint32_t samples;
static volatile uint32_t rng_state = 0x2468ACE1u;
static volatile uint8_t playing = 1;
static volatile uint8_t cur_step;
static volatile uint8_t beat_flash;
static volatile int8_t ui_pad = -1;         /* active glitch pad 0..15, or -1 */
static volatile uint8_t ui_iwish_active;
static volatile uint8_t ui_iwish_note = 60;
static volatile float ui_bo_div_now = 4.0f;
static volatile uint8_t scope_lock;
static volatile uint8_t scope_ready;
static volatile float select_scrub = 0.0f;  /* -1..+1 from SELECT encoder */

/* Input command flags copied safely into render() */
static volatile int8_t manual_pad = -1;     /* held GLITCH touch key 0..15 or -1 */
static volatile int8_t manual_iwish_note = -1;
static volatile int8_t midi_iwish_note = -1;

/* Precomputed audio parameters (updated from main loop) */
static struct {
    uint8_t source, mode, bo_lfo_on, spiral_on, grit_on, arp_on;
    float src_tone, src_drive;
    float bo_forced_len, bo_div_base, bo_smooth;
    float shift_hz, spiral_fb, geom_grit;
    float wet_mix, drive_amt;
    float arp_density, swing;
    float step_samples;
    uint8_t seq[16];
} P;

static float fast_noise(void) {
    uint32_t x = rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_state = x;
    return (float)(int32_t)x * (1.0f / 2147483648.0f);
}

/* ---- internal psy/goa source generator state ---- */
static struct {
    int32_t step_left;
    uint8_t step;
    /* Oscillators & drum phases */
    jt_osc_t osc1, osc2, osc3;
    float kick_ph, kick_env, kick_pitch;
    float snare_ph, snare_env, hat_env, rim_ph, rim_env;
    float acid_env, acid_note, acid_target;
    float fm_car_ph, fm_mod_ph, fm_env, fm_sub_env;
    float alien_ph, alien_env, alien_f1, alien_f2;
    float drone_lfo_ph;
    /* Clocked 9-bit LFSR (Atari TIA-style pitched noise) */
    uint16_t lfsr;
    float lfsr_ph, lfsr_inc, lfsr_val, noise_env;
    /* Filters */
    jt_svf_t svf1, svf2;
    float hp_x, hp_y;
    /* Auto-glitch active step choice */
    int8_t seq_pad;
} src;

/* ---- FSU / Glitch DSP state ---- */
static struct {
    uint32_t w;                             /* FSU ring buffer write index */
    int8_t active_pad;                      /* -1 = dry, 0..15 = pad FX */
    uint8_t prev_iwish;
    float prev_iwish_note;

    /* Buffer Override state */
    uint32_t bo_base;
    uint32_t bo_age;
    uint32_t bo_mini_pos;
    jt_lfo_t bo_lfo;

    /* Stutter / Reverse / Tape-Stop state */
    uint32_t freeze_anchor;
    uint32_t stut_pos;
    float tape_delay;
    float tape_rate;
    float tape_read_pos;
    uint8_t tape_frozen;
    float rev_pos;
    float rev_len;

    /* I Wish micro-loop freezer state */
    uint32_t iw_anchor;
    float iw_phase;
    float iw_env;

    /* Geometer waveform landmark polygonizer state */
    float geom_buf[64];
    uint8_t geom_w;
    int geom_age;
    int geom_span;
    float geom_prev_y;
    float geom_next_y;
    float geom_slope;
    float geom_cur_y;
    float geom_peak_y;

    /* 24-stage cascaded allpass laser disperser */
    float disp_z[DISP_STAGES];
    float disp_lfo;
    float disp_fb;
    float scrub_pos;
    float scrub_rate;

    /* Bode Hilbert frequency shifter (16 kHz) */
    /* Olli Niemitalo 4+4 2nd-order allpass Hilbert pair: 90 deg +/- 0.7 deg */
    float ha_x1[4], ha_x2[4], ha_y1[4], ha_y2[4];
    float hb_x1[4], hb_x2[4], hb_y1[4], hb_y2[4];
    float hb_delay;
    float hilb_ph;
    float hilb_lp, hilb_hp_x, hilb_hp_y;
    uint32_t hilb_w;
    float hilb_half_in, hilb_wet_prev, hilb_wet_now;
    int hilb_alt;

    /* Output DC blocker & scope capture */
    float out_dc_x, out_dc_y;
    int scope_idx;
    uint8_t scope_capturing;
} fsu;

static void sync_params(void) {
    jt_irq_off();
    P.source = cfg.source;
    P.mode = cfg.mode;
    P.bo_lfo_on = cfg.bo_lfo_on;
    P.spiral_on = cfg.spiral_on;
    P.grit_on = cfg.grit_on;
    P.arp_on = cfg.arp_on;
    P.src_tone = cfg.src_tone;
    P.src_drive = cfg.src_drive;
    P.bo_forced_len = 512.0f + cfg.bo_size * 3000.0f;       /* 16 ms .. 110 ms */
    P.bo_div_base = 1.5f + cfg.bo_div * 18.5f;              /* 1.5 .. 20.0 */
    P.bo_smooth = cfg.bo_smooth;
    P.shift_hz = (cfg.shift_norm - 0.5f) * 300.0f;          /* -150 .. +150 Hz */
    P.spiral_fb = 0.15f + cfg.spiral_fb * 0.72f;            /* 0.15 .. 0.87 */
    P.geom_grit = cfg.geom_grit;
    P.wet_mix = cfg.wet_mix;
    P.drive_amt = cfg.drive_amt;
    P.arp_density = cfg.arp_density;
    P.swing = cfg.swing * 0.32f;
    P.step_samples = SR * 15.0f / (float)cfg.bpm;           /* 16th-note step */
    for (int i = 0; i < 16; i++) P.seq[i] = cfg.seq[i];
    jt_irq_on();
}

static void init_dsp(void) {
    volatile int16_t *p1 = fsu_buf;
    for (int i = 0; i < FSU_LEN; i++) p1[i] = 0;
    volatile int16_t *p2 = hilb_buf;
    for (int i = 0; i < HILB_LEN; i++) p2[i] = 0;
    volatile int16_t *p3 = scope_buf;
    for (int i = 0; i < SCOPE_LEN; i++) p3[i] = 0;
    volatile float *p4 = fsu.disp_z;
    for (int i = 0; i < DISP_STAGES; i++) p4[i] = 0.0f;
    volatile float *p5 = fsu.geom_buf;
    for (int i = 0; i < 64; i++) p5[i] = 0.0f;

    src.osc1.wave = JT_WAVE_SAW;
    src.osc2.wave = JT_WAVE_SAW;
    src.osc3.wave = JT_WAVE_SQUARE;
    src.acid_note = 40.0f;
    src.acid_target = 40.0f;
    src.lfsr = 0x1A5u;
    src.lfsr_inc = 0.08f;
    src.alien_f1 = 700.0f;
    src.alien_f2 = 1800.0f;
    src.seq_pad = -1;

    fsu.active_pad = -1;
    fsu.bo_lfo.wave = JT_LFO_TRIANGLE;
    jt_lfo_hz(&fsu.bo_lfo, 1.8f, SR / (float)JT_AUDIO_BLOCK);
    fsu.geom_span = 14;
    fsu.rev_len = 2000.0f;
    fsu.tape_rate = 1.0f;

    jt_svf_set(&src.svf1, 1200.0f, 0.55f, SR);
    jt_svf_set(&src.svf2, 2200.0f, 0.65f, SR);
}

/* ---- trigger next 16th-note step in internal source + auto-glitch ---- */
static void trigger_step(void) {
    uint8_t s = src.step;
    cur_step = s;
    src.step = (uint8_t)((s + 1u) & 15u);
    if ((s & 3u) == 0u) beat_flash = 1;

    /* Decide auto-glitch pad for this step if ARP sequencer is enabled */
    if (P.arp_on) {
        uint8_t slot = P.seq[s];
        if (slot == GSLOT_DRY) {
            /* At high density (> 0.72), occasionally inject generative glitches on offbeats */
            float roll = 0.5f + 0.5f * fast_noise();
            if (P.arp_density > 0.72f && roll < (P.arp_density - 0.72f) * 1.4f) {
                uint8_t gen = (uint8_t)(1u + ((rng_state >> 8) % (GSLOTS - 1)));
                src.seq_pad = (int8_t)GSLOT_TO_PAD[gen];
            } else {
                src.seq_pad = -1;
            }
        } else {
            float roll = 0.5f + 0.5f * fast_noise();
            if (roll <= P.arp_density + 0.15f) src.seq_pad = (int8_t)GSLOT_TO_PAD[slot];
            else src.seq_pad = -1;
        }
    } else {
        src.seq_pad = -1;
    }

    switch (P.source) {
    case SRC_ACID:
        src.acid_target = (float)ACID_NOTE[s];
        src.acid_env = ACID_ACC[s] ? 1.0f : 0.62f;
        if ((s & 3u) == 0u) {
            src.kick_env = 1.0f;
            src.kick_pitch = 1.0f;
            src.kick_ph = 0.0f;
        }
        if ((s & 1u) == 1u) src.hat_env = (s & 3u) == 2u ? 0.85f : 0.48f;
        else if ((s & 3u) == 2u) src.hat_env = 0.75f;
        break;

    case SRC_FMGRID:
        src.acid_target = (float)FM_NOTE[s];
        src.fm_env = (s & 3u) == 0u ? 1.0f : ((s & 1u) ? 0.58f : 0.82f);
        src.fm_sub_env = 1.0f;
        if ((s & 3u) == 0u) {
            src.kick_env = 0.92f;
            src.kick_pitch = 1.0f;
            src.kick_ph = 0.0f;
        }
        break;

    case SRC_BREAK:
        /* Punchy Goa/Jungle breakbeat */
        if (s == 0 || s == 3 || s == 10 || s == 11) {
            src.kick_env = (s == 0 || s == 10) ? 1.0f : 0.78f;
            src.kick_pitch = 1.0f;
            src.kick_ph = 0.0f;
        }
        if (s == 4 || s == 12 || s == 7 || s == 15) {
            src.snare_env = (s == 4 || s == 12) ? 1.0f : 0.52f;
            src.snare_ph = 0.0f;
        }
        if (s == 2 || s == 6 || s == 9 || s == 14) {
            src.rim_env = 0.75f;
            src.rim_ph = 0.0f;
        }
        src.hat_env = (s & 1u) ? 0.65f : 0.35f;
        break;

    case SRC_ALIEN:
        src.acid_target = (float)ALIEN_NOTE[s];
        src.alien_env = 1.0f;
        src.alien_f1 = 260.0f + ((float)((s * 73u + (rng_state & 31u)) & 63u)) * 22.0f;
        src.alien_f2 = 1100.0f + ((float)((s * 41u + ((rng_state >> 6) & 31u)) & 63u)) * 45.0f;
        if ((s & 3u) == 0u) { src.kick_env = 0.75f; src.kick_pitch = 1.0f; src.kick_ph = 0.0f; }
        break;

    case SRC_DRONE:
        if (s == 0 || s == 8) src.acid_target = (s == 0) ? 45.0f : 46.0f; /* A2 -> Bb2 Goa tension */
        src.hat_env = (s & 3u) == 2u ? 0.35f : 0.0f;
        break;

    case SRC_NOISE:
    default:
        src.noise_env = (s & 3u) == 0u ? 1.0f : ((s & 1u) ? 0.72f : 0.45f);
        src.lfsr_inc = 0.025f + (0.04f + 0.32f * P.src_tone) * (0.25f + 0.75f * ((float)((s * 5u + 3u) & 15u) * (1.0f / 15.0f)));
        if ((s & 3u) == 0u) { src.kick_env = 0.88f; src.kick_pitch = 1.0f; src.kick_ph = 0.0f; }
        break;
    }
}

/* ---- compute one sample of the internal psy/goa source ---- */
static float source_sample(float acid_hz, float fm_car_inc, float fm_mod_inc, float drone_inc) {
    float out = 0.0f;

    /* Shared punchy psy kick helper */
    float kick = 0.0f;
    if (src.kick_env > 0.001f) {
        float k_hz = 46.0f + 240.0f * src.kick_pitch * src.kick_pitch;
        src.kick_ph += k_hz / SR;
        if (src.kick_ph >= 1.0f) src.kick_ph -= 1.0f;
        kick = jt_sin(src.kick_ph) * src.kick_env;
        src.kick_pitch *= 0.9968f;
        src.kick_env *= 0.9992f;
    }

    switch (P.source) {
    case SRC_ACID: {
        jt_osc_hz(&src.osc1, acid_hz, SR);
        float raw = jt_osc_next(&src.osc1);
        float lp = jt_svf_next(&src.svf1, raw * (0.85f + 0.75f * P.src_drive));
        float acid = jt_softclip(lp * (1.1f + 1.2f * P.src_drive)) * (0.25f + 0.75f * src.acid_env);
        float hat = 0.0f;
        if (src.hat_env > 0.002f) {
            float nz = fast_noise();
            float hp = nz - src.hp_x + 0.82f * src.hp_y;
            src.hp_x = nz; src.hp_y = hp;
            hat = hp * src.hat_env * 0.28f;
            src.hat_env *= 0.9978f;
        }
        src.acid_env *= 0.99945f;
        out = acid * 0.62f + kick * 0.52f + hat;
        break;
    }

    case SRC_FMGRID: {
        /* Darkpsy sub-octave FM: modulator sits 2 octaves below & sweeps via envelope */
        float mod_step = fm_mod_inc * (0.35f + 1.8f * src.fm_sub_env);
        src.fm_mod_ph += mod_step;
        if (src.fm_mod_ph >= 1.0f) src.fm_mod_ph -= 1.0f;
        float mod = jt_sin(src.fm_mod_ph);
        float idx = (0.18f + 0.85f * P.src_drive) * (0.25f + 0.75f * src.fm_env);
        src.fm_car_ph += fm_car_inc;
        if (src.fm_car_ph >= 1.0f) src.fm_car_ph -= 1.0f;
        float car = jt_sin(wrap01(src.fm_car_ph + mod * idx));
        jt_svf_next(&src.svf1, car * 1.15f);
        float squelch = jt_softclip((src.svf1.band * 1.35f + src.svf1.low * 0.55f) * (1.0f + 1.4f * P.src_drive));
        src.fm_env *= 0.99935f;
        src.fm_sub_env *= 0.9988f;
        out = squelch * 0.62f + kick * 0.48f;
        break;
    }

    case SRC_BREAK: {
        float sn = 0.0f;
        if (src.snare_env > 0.002f) {
            src.snare_ph += (175.0f + 120.0f * src.snare_env) / SR;
            if (src.snare_ph >= 1.0f) src.snare_ph -= 1.0f;
            float body = jt_sin(src.snare_ph) * 0.55f;
            float nz = fast_noise();
            jt_svf_next(&src.svf1, nz);
            sn = (body + src.svf1.band * 1.25f) * src.snare_env;
            src.snare_env *= 0.9986f;
        }
        float rim = 0.0f;
        if (src.rim_env > 0.002f) {
            src.rim_ph += (680.0f + 340.0f * P.src_tone) / SR;
            if (src.rim_ph >= 1.0f) src.rim_ph -= 1.0f;
            rim = jt_sin(src.rim_ph) * (src.rim_ph < 0.5f ? 1.0f : -0.6f) * src.rim_env * 0.55f;
            src.rim_env *= 0.9972f;
        }
        float hat = 0.0f;
        if (src.hat_env > 0.002f) {
            float nz = fast_noise();
            float hp = nz - src.hp_x + 0.85f * src.hp_y;
            src.hp_x = nz; src.hp_y = hp;
            hat = hp * src.hat_env * 0.34f;
            src.hat_env *= 0.9981f;
        }
        out = jt_softclip((kick * 0.72f + sn * 0.70f + rim + hat) * (1.0f + 0.75f * P.src_drive));
        break;
    }

    case SRC_ALIEN: {
        /* S&H alien laser/voice chatter + dual formant resonator */
        float chirp = acid_hz * (0.65f + 1.45f * src.alien_env * src.alien_env);
        src.alien_ph += chirp / SR;
        if (src.alien_ph >= 1.0f) src.alien_ph -= 1.0f;
        float exc = (src.alien_ph < 0.28f ? 1.0f : -0.35f) + 0.35f * jt_sin(wrap01(src.alien_ph * 3.0f));
        jt_svf_next(&src.svf1, exc);
        jt_svf_next(&src.svf2, exc);
        float voice = (src.svf1.band * 0.9f + src.svf2.band * 0.85f) * (0.2f + 0.8f * src.alien_env);
        src.alien_env *= 0.9992f;
        out = jt_softclip(voice * (1.1f + 0.9f * P.src_drive)) * 0.65f + kick * 0.42f;
        break;
    }

    case SRC_DRONE: {
        /* Shimmering detuned supersaw + ring-mod chord */
        src.osc1.inc = drone_inc;
        src.osc2.inc = drone_inc * 1.007f;
        src.osc3.inc = drone_inc * 1.498f;                  /* fifth */
        float s1 = jt_osc_next(&src.osc1);
        float s2 = jt_osc_next(&src.osc2);
        float s3 = jt_osc_next(&src.osc3);
        float rm = s1 * s3 * (0.35f + 0.65f * P.src_drive);
        float raw = (s1 + s2 + s3 * 0.65f) * 0.32f + rm * 0.35f;
        float filt = jt_svf_next(&src.svf1, raw);
        out = jt_softclip(filt * (1.0f + 0.85f * P.src_drive)) * 0.85f;
        break;
    }

    case SRC_NOISE:
    default: {
        /* Clocked 9-bit LFSR pitched psy percussion + resonant bandpass sweep */
        src.lfsr_ph += src.lfsr_inc;
        if (src.lfsr_ph >= 1.0f) {
            src.lfsr_ph -= 1.0f;
            uint16_t b = (uint16_t)(((src.lfsr >> 0) ^ (src.lfsr >> 4)) & 1u);
            src.lfsr = (uint16_t)((src.lfsr >> 1) | (b << 8));
            if (src.lfsr == 0) src.lfsr = 0x1A5u;
            src.lfsr_val = (src.lfsr & 1u) ? 1.0f : -1.0f;
        }
        jt_svf_next(&src.svf1, src.lfsr_val);
        float perc = (src.svf1.band * 1.15f + src.lfsr_val * 0.25f * P.src_drive) * (0.18f + 0.82f * src.noise_env);
        src.noise_env *= 0.9991f;
        out = jt_softclip(perc * (1.0f + 0.75f * P.src_drive)) * 0.65f + kick * 0.45f;
        break;
    }
    }
    return out;
}

/* ---- FSU ring buffer linear-interpolated read at arbitrary index ---- */
static inline float fsu_read_frac(float pos) {
    int32_t i0 = (int32_t)pos;
    if (pos < (float)i0) i0--;
    float frac = pos - (float)i0;
    uint32_t a = (uint32_t)i0 & FSU_MASK;
    uint32_t b = (a + 1u) & FSU_MASK;
    float va = (float)fsu_buf[a];
    float vb = (float)fsu_buf[b];
    return (va + (vb - va) * frac) * (1.0f / 32767.0f);
}

/* ---- Bode Hilbert frequency shifter at 16 kHz ---- */
/* Olli Niemitalo 4+4 2nd-order allpass pair: H(z) = (c + z^-2) / (1 + c*z^-2) */
static const float HILB_A[4] = {0.6923878f, 0.9360654f, 0.9882295f, 0.9987488f};
static const float HILB_B[4] = {0.4021921f, 0.8561711f, 0.9722910f, 0.9952885f};

static float hilbert_step_16k(float x, float shift_hz, float fb) {
    /* Read delayed sample (~105 ms @ 16 kHz = 1680 samples) */
    uint32_t r = (fsu.hilb_w - 1680u) & HILB_MASK;
    float d = (float)hilb_buf[r] * (1.0f / 32767.0f);

    /* Split delayed return into 90-degree quadrature pair (re, im) */
    float a = d;
    for (int k = 0; k < 4; k++) {
        float c = HILB_A[k];
        float y = c * (a - fsu.ha_y2[k]) + fsu.ha_x2[k];
        fsu.ha_x2[k] = fsu.ha_x1[k]; fsu.ha_x1[k] = a;
        fsu.ha_y2[k] = fsu.ha_y1[k]; fsu.ha_y1[k] = y;
        a = y;
    }
    float b = fsu.hb_delay;
    fsu.hb_delay = d;
    for (int k = 0; k < 4; k++) {
        float c = HILB_B[k];
        float y = c * (b - fsu.hb_y2[k]) + fsu.hb_x2[k];
        fsu.hb_x2[k] = fsu.hb_x1[k]; fsu.hb_x1[k] = b;
        fsu.hb_y2[k] = fsu.hb_y1[k]; fsu.hb_y1[k] = y;
        b = y;
    }

    /* Quadrature oscillator at shift_hz */
    fsu.hilb_ph = wrap01(fsu.hilb_ph + shift_hz * (1.0f / FX_SR));
    float s = jt_sin(fsu.hilb_ph);
    float c_ph = fsu.hilb_ph + 0.25f;
    if (c_ph >= 1.0f) c_ph -= 1.0f;
    float c = jt_sin(c_ph);

    float shifted = a * c - b * s;

    /* HPF + LPF damping + softclip inside feedback loop */
    float hp = shifted - fsu.hilb_hp_x + 0.985f * fsu.hilb_hp_y;
    fsu.hilb_hp_x = shifted;
    fsu.hilb_hp_y = hp;
    fsu.hilb_lp += (hp - fsu.hilb_lp) * 0.58f;

    float loop = jt_softclip(x * 0.72f + fsu.hilb_lp * fb);
    hilb_buf[fsu.hilb_w] = float_to_i16(loop);
    fsu.hilb_w = (fsu.hilb_w + 1u) & HILB_MASK;
    return fsu.hilb_lp;
}

/* ---- DestroyFX Geometer waveform landmark decimator / polygonizer ---- */
static float geometer_step(float x, int span, float grit, bool fold_mode) {
    /* Track local peak landmark over each `span` window and draw straight line segments */
    if (absf(x) > absf(fsu.geom_peak_y)) fsu.geom_peak_y = x;
    fsu.geom_age++;
    if (fsu.geom_age >= span) {
        fsu.geom_prev_y = fsu.geom_next_y;
        fsu.geom_next_y = fsu.geom_peak_y;
        fsu.geom_peak_y = x;
        fsu.geom_age = 0;
        fsu.geom_span = span;
        fsu.geom_slope = (fsu.geom_next_y - fsu.geom_prev_y) / (float)span;
        fsu.geom_cur_y = fsu.geom_prev_y;
    }
    float y = fsu.geom_cur_y;
    fsu.geom_cur_y += fsu.geom_slope;

    if (fold_mode || grit > 0.05f) {
        /* Angular wavefolder + step quantizer */
        float drive = 1.0f + grit * (fold_mode ? 3.2f : 1.3f);
        float z = y * drive;
        /* Triangle fold into [-1, 1] */
        if (z > 1.0f) z = 2.0f - z;
        else if (z < -1.0f) z = -2.0f - z;
        z = clampf(z, -1.0f, 1.0f);
        if (fold_mode) {
            float levels = 3.0f + (1.0f - grit) * 9.0f;
            z = (float)(int)(z * levels + (z >= 0.0f ? 0.5f : -0.5f)) / levels;
        }
        y = z;
    }
    return y;
}

/* ---- 24-stage cascaded allpass laser disperser ---- */
static float disperser_step(float x, float coef, float fb) {
    float s = jt_softclip(x + fsu.disp_fb * fb);
    for (int k = 0; k < DISP_STAGES; k++) {
        float z = fsu.disp_z[k];
        float v = s - coef * z;
        float y = coef * v + z;
        fsu.disp_z[k] = v;
        s = y;
    }
    fsu.disp_fb = s;
    return s;
}

/* ---- audio render interrupt (64 samples = 2 ms @ 32 kHz) ---- */
static void render(int16_t *out, int n) {
    /* Block-rate updates (500 Hz) */
    src.acid_note += (src.acid_target - src.acid_note) * 0.28f;
    float acid_hz = jt_note_hz(src.acid_note);
    float fm_car_inc = acid_hz * (1.0f / SR);
    float fm_mod_inc = (acid_hz * 0.25f) * (1.0f / SR);     /* 2 octaves below carrier */
    float drone_inc = jt_note_hz(src.acid_note) * (1.0f / SR);

    /* Update source SVF filters once per block */
    if (P.source == SRC_ACID) {
        float cut = 180.0f + (1400.0f + 4200.0f * P.src_tone) * src.acid_env * src.acid_env + 900.0f * P.src_tone;
        jt_svf_set(&src.svf1, clampf(cut, 120.0f, 9500.0f), 0.35f + 0.56f * P.src_drive, SR);
    } else if (P.source == SRC_FMGRID) {
        float cut = 280.0f + (900.0f + 3600.0f * P.src_tone) * src.fm_env;
        jt_svf_set(&src.svf1, clampf(cut, 180.0f, 8200.0f), 0.45f + 0.45f * P.src_drive, SR);
    } else if (P.source == SRC_BREAK) {
        jt_svf_set(&src.svf1, 1400.0f + 2800.0f * P.src_tone, 0.32f, SR);
    } else if (P.source == SRC_ALIEN) {
        float scale = 0.65f + 0.85f * P.src_tone;
        jt_svf_set(&src.svf1, clampf(src.alien_f1 * scale, 180.0f, 6500.0f), 0.72f, SR);
        jt_svf_set(&src.svf2, clampf(src.alien_f2 * scale, 400.0f, 8800.0f), 0.76f, SR);
    } else if (P.source == SRC_DRONE) {
        src.drone_lfo_ph = wrap01(src.drone_lfo_ph + 0.00055f);
        float lfo = 0.5f + 0.5f * jt_sin(src.drone_lfo_ph);
        float cut = 320.0f + (600.0f + 3800.0f * P.src_tone) * (0.25f + 0.75f * lfo);
        jt_svf_set(&src.svf1, clampf(cut, 220.0f, 8600.0f), 0.38f + 0.44f * P.src_drive, SR);
    } else {
        float cut = 450.0f + (1600.0f + 4200.0f * P.src_tone) * src.noise_env;
        jt_svf_set(&src.svf1, clampf(cut, 220.0f, 8500.0f), 0.52f + 0.38f * P.src_drive, SR);
    }

    /* Buffer Override divisor LFO */
    float lfo_val = jt_lfo_next(&fsu.bo_lfo);
    float scrub = select_scrub;                             /* -1..+1 */

    /* Disperser sweep LFO */
    fsu.disp_lfo = wrap01(fsu.disp_lfo + 0.0045f);
    float disp_coef = clampf(0.68f + 0.16f * jt_sin(fsu.disp_lfo) + 0.10f * scrub, 0.42f, 0.89f);

    /* Determine effective mode for this block:
     * Priority: MIDI IWISH > Manual IWISH > Manual GLITCH pad > Auto-Glitch sequencer */
    int8_t iw_note = midi_iwish_note;
    if (iw_note < 0 && P.mode == MODE_IWISH) iw_note = manual_iwish_note;
    bool iw_on = (iw_note >= 0);

    int8_t eff_pad = -1;
    if (!iw_on) {
        if (P.mode == MODE_GLITCH && manual_pad >= 0) eff_pad = manual_pad;
        else if (P.arp_on && src.seq_pad >= 0) eff_pad = src.seq_pad;
    }

    /* Handle I Wish engage / pitch switch */
    if (iw_on) {
        if (!fsu.prev_iwish) {
            fsu.iw_anchor = fsu.w;
            fsu.iw_phase = 0.0f;
            fsu.iw_env = 0.0f;
        }
        fsu.prev_iwish = 1;
        fsu.prev_iwish_note = (float)iw_note;
        ui_iwish_active = 1;
        ui_iwish_note = (uint8_t)iw_note;
        ui_pad = -1;
    } else {
        fsu.prev_iwish = 0;
        ui_iwish_active = 0;
        ui_pad = eff_pad;
    }

    /* Handle Glitch pad transitions */
    if (eff_pad != fsu.active_pad) {
        fsu.active_pad = eff_pad;
        fsu.freeze_anchor = fsu.w;
        fsu.bo_age = 0;
        fsu.bo_mini_pos = 0;
        fsu.stut_pos = 0;
        fsu.tape_delay = 1.0f;
        fsu.tape_rate = 1.0f;
        fsu.tape_frozen = 0;
        fsu.tape_read_pos = (float)fsu.w;
        fsu.rev_pos = 0.0f;
        fsu.rev_len = clampf(P.step_samples * 0.5f, 384.0f, 3600.0f);
        fsu.scrub_pos = (float)((fsu.w - 1024u) & FSU_MASK);
        fsu.scrub_rate = 1.0f;
        if (eff_pad >= 0 && eff_pad <= 3) {
            /* Instant slice capture of the audio that just occurred */
            uint32_t init_mini = (uint32_t)(P.bo_forced_len / (float)(2 << eff_pad));
            if (init_mini < 32u) init_mini = 32u;
            if (init_mini > 1800u) init_mini = 1800u;
            fsu.bo_base = (fsu.w - init_mini) & FSU_MASK;
            fsu.bo_age = init_mini;
        }
    }

    /* Precompute active Buffer Override parameters for this block */
    float bo_div = P.bo_div_base;
    if (eff_pad >= 0 && eff_pad <= 3) {
        static const float PAD_DIV[4] = {2.0f, 4.0f, 8.0f, 16.0f};
        bo_div = PAD_DIV[eff_pad] * (0.55f + 0.90f * (P.bo_div_base * (1.0f / 20.0f)));
    }
    bo_div *= jt_exp2(scrub * 1.15f);
    if (P.bo_lfo_on) bo_div *= jt_exp2(lfo_val * 0.85f);
    bo_div = clampf(bo_div, 1.5f, 48.0f);
    ui_bo_div_now = bo_div;

    uint32_t bo_forced = (uint32_t)clampf(P.bo_forced_len, 480.0f, 3600.0f);
    uint32_t bo_mini = (uint32_t)((float)bo_forced / bo_div);
    if (bo_mini < 24u) bo_mini = 24u;
    if (bo_mini > bo_forced) bo_mini = bo_forced;
    uint32_t bo_xfade = (uint32_t)((float)bo_mini * 0.24f * P.bo_smooth);
    if (bo_xfade > 128u) bo_xfade = 128u;

    /* Precompute I Wish loop period for this block */
    float iw_period = 120.0f;
    if (iw_on) {
        float hz = jt_note_hz((float)iw_note);
        iw_period = clampf(SR / hz, 12.0f, 3600.0f);
    }
    float iw_scrub_back = (0.5f + 0.5f * scrub) * 2400.0f;

    /* Geometer decimation span */
    int geom_span = (int)(6.0f + 26.0f * (0.35f + 0.65f * P.geom_grit) * jt_exp2(scrub * 0.65f));
    if (geom_span < 4) geom_span = 4;
    if (geom_span > 44) geom_span = 44;

    /* Spiral shift & feedback for this block */
    bool spiral_active = (P.spiral_on != 0) || (eff_pad == 12) || (eff_pad == 13);
    float sp_hz = P.shift_hz;
    float sp_fb = P.spiral_fb;
    float sp_mix = P.spiral_on ? (0.38f + 0.35f * P.wet_mix) : 0.0f;
    if (eff_pad == 12) {
        sp_hz = 75.0f + 65.0f * scrub;
        sp_fb = 0.82f;
        sp_mix = 0.85f;
    } else if (eff_pad == 13) {
        sp_hz = -75.0f + 65.0f * scrub;
        sp_fb = 0.82f;
        sp_mix = 0.85f;
    }

    /* Check whether the FSU ring buffer should keep recording live audio */
    bool freeze_write = (!playing) || iw_on ||
                        (eff_pad == 4) || (eff_pad == 5) ||
                        (eff_pad == 8) || (eff_pad == 9) ||
                        ((eff_pad == 6 || eff_pad == 7) && fsu.tape_frozen);

    /* Stutter length (1/32 or 1/64 note, clamped to buffer) */
    uint32_t stut_len = (uint32_t)(P.step_samples * (eff_pad == 5 ? 0.25f : 0.5f));
    if (stut_len < 128u) stut_len = 128u;
    if (stut_len > 3600u) stut_len = 3600u;

    /* Decide if we start a fresh OLED scope snapshot on this block */
    if (!scope_lock && !scope_ready && !fsu.scope_capturing) {
        fsu.scope_capturing = 1;
        fsu.scope_idx = 0;
    }

    for (int i = 0; i < n; i++) {
        samples++;

        /* Step clock runs when playing */
        float live_src = 0.0f;
        if (playing) {
            if (--src.step_left <= 0) {
                float len = P.step_samples * ((src.step & 1u) ? (1.0f - P.swing) : (1.0f + P.swing));
                src.step_left += (int32_t)len;
                if (src.step_left < 64) src.step_left = 64;
                trigger_step();
            }
            live_src = source_sample(acid_hz, fm_car_inc, fm_mod_inc, drone_inc);
            if (!freeze_write) {
                fsu_buf[fsu.w] = float_to_i16(live_src);
                fsu.w = (fsu.w + 1u) & FSU_MASK;
            }
        }

        /* ---- Process active FSU / Glitch effect ---- */
        float fx_sig = live_src;

        if (iw_on) {
            /* Infected Mushroom "I Wish" pitch-quantized micro-loop freezer */
            float start = (float)fsu.iw_anchor - iw_period - iw_scrub_back;
            float s0 = fsu_read_frac(start + fsu.iw_phase);

            /* Light optional smoothing at splice edge unless heavy grit is on */
            float splice_fade = 4.0f * (1.0f - 0.75f * P.drive_amt);
            if (splice_fade > 1.0f && fsu.iw_phase < splice_fade) {
                float t = fsu.iw_phase / splice_fade;
                float s_prev = fsu_read_frac(start + iw_period - splice_fade + fsu.iw_phase);
                s0 = s_prev + (s0 - s_prev) * t;
            }
            fsu.iw_phase += 1.0f;
            while (fsu.iw_phase >= iw_period) fsu.iw_phase -= iw_period;

            /* Smooth 2 ms attack to prevent hard click on key press */
            if (fsu.iw_env < 1.0f) {
                fsu.iw_env += 0.018f;
                if (fsu.iw_env > 1.0f) fsu.iw_env = 1.0f;
            }
            /* Erez Eisen overdrive grit turns splice edges into vocal harmonics */
            float drive = P.grit_on ? (1.8f + 3.2f * P.drive_amt) : 1.15f;
            fx_sig = jt_softclip(s0 * drive) * fsu.iw_env;
        } else if (eff_pad >= 0 && eff_pad <= 3) {
            /* DestroyFX Buffer Override */
            if (fsu.bo_age >= bo_forced) {
                fsu.bo_base = fsu.w;
                fsu.bo_age = 0;
                fsu.bo_mini_pos = 0;
            }
            if (fsu.bo_age < bo_mini && playing) {
                /* First pass of forced buffer: live audio is being written */
                fx_sig = live_src;
            } else {
                uint32_t idx = (fsu.bo_base + fsu.bo_mini_pos) & FSU_MASK;
                float s0 = (float)fsu_buf[idx] * (1.0f / 32767.0f);
                if (bo_xfade > 1u && fsu.bo_mini_pos < bo_xfade) {
                    float t = (float)fsu.bo_mini_pos / (float)bo_xfade;
                    uint32_t tail_idx = (fsu.bo_base + bo_mini - bo_xfade + fsu.bo_mini_pos) & FSU_MASK;
                    float s1 = (float)fsu_buf[tail_idx] * (1.0f / 32767.0f);
                    s0 = s1 + (s0 - s1) * t;
                }
                fx_sig = s0;
            }
            fsu.bo_age++;
            fsu.bo_mini_pos++;
            if (fsu.bo_mini_pos >= bo_mini) fsu.bo_mini_pos = 0;
        } else if (eff_pad == 4 || eff_pad == 5) {
            /* Micro-Stutter / Ratchet (1/32 & 1/64 rhythmic freeze) */
            uint32_t base = (fsu.freeze_anchor - stut_len) & FSU_MASK;
            uint32_t idx = (base + fsu.stut_pos) & FSU_MASK;
            float s0 = (float)fsu_buf[idx] * (1.0f / 32767.0f);
            if (fsu.stut_pos < 24u) {
                float t = (float)fsu.stut_pos * (1.0f / 24.0f);
                uint32_t prev = (base + stut_len - 24u + fsu.stut_pos) & FSU_MASK;
                float s1 = (float)fsu_buf[prev] * (1.0f / 32767.0f);
                s0 = s1 + (s0 - s1) * t;
            }
            /* Subtle ratchet decay accent on 1/64 */
            float env = (eff_pad == 5) ? (1.0f - 0.35f * ((float)fsu.stut_pos / (float)stut_len)) : 1.0f;
            fx_sig = s0 * env;
            if (++fsu.stut_pos >= stut_len) fsu.stut_pos = 0;
        } else if (eff_pad == 6 || eff_pad == 7) {
            /* Tape-Stop (slow ~360 ms or fast ~135 ms pitch-rate ramp to 0) */
            float dec = (eff_pad == 6) ? (1.0f / 11500.0f) : (1.0f / 4300.0f);
            if (fsu.tape_rate > 0.0f) {
                fsu.tape_rate -= dec;
                if (fsu.tape_rate < 0.0f) fsu.tape_rate = 0.0f;
            }
            if (!fsu.tape_frozen) {
                fsu.tape_delay += (1.0f - fsu.tape_rate);
                if (fsu.tape_delay >= 3400.0f || !playing) {
                    fsu.tape_frozen = 1;
                    fsu.tape_read_pos = (float)fsu.w - fsu.tape_delay;
                } else {
                    fx_sig = fsu_read_frac((float)fsu.w - fsu.tape_delay);
                }
            }
            if (fsu.tape_frozen) {
                fx_sig = fsu_read_frac(fsu.tape_read_pos);
                fsu.tape_read_pos += fsu.tape_rate;
            }
            /* Smooth fade to silence at the very bottom of the brake */
            if (fsu.tape_rate < 0.06f) fx_sig *= fsu.tape_rate * (1.0f / 0.06f);
        } else if (eff_pad == 8 || eff_pad == 9) {
            /* Reverse (-1.0x and -0.5x half-speed reverse) */
            float spd = (eff_pad == 8) ? 1.0f : 0.5f;
            float rpos = (float)fsu.freeze_anchor - 2.0f - fsu.rev_pos;
            float s0 = fsu_read_frac(rpos);
            /* Short 32-sample window crossfade at wrap */
            if (fsu.rev_pos < 32.0f) s0 *= fsu.rev_pos * (1.0f / 32.0f);
            else if (fsu.rev_pos > fsu.rev_len - 32.0f) s0 *= (fsu.rev_len - fsu.rev_pos) * (1.0f / 32.0f);
            fsu.rev_pos += spd;
            if (fsu.rev_pos >= fsu.rev_len) fsu.rev_pos -= fsu.rev_len;
            fx_sig = s0;
        } else if (eff_pad == 10 || eff_pad == 11) {
            /* DestroyFX Geometer polygonizer & bit-fold shard */
            float in_g = playing ? live_src : fsu_read_frac((float)(fsu.w - ((samples >> 0) & 1023u)));
            fx_sig = geometer_step(in_g, geom_span, P.geom_grit, eff_pad == 11);
        } else if (eff_pad == 14) {
            /* 24-stage Allpass Laser Disperser */
            float in_d = playing ? live_src : fsu_read_frac((float)(fsu.w - (samples & 1023u)));
            fx_sig = disperser_step(in_d, disp_coef, 0.42f);
        } else if (eff_pad == 15) {
            /* Pitch-drop scrub into 24-stage Allpass Laser Disperser */
            fsu.scrub_rate *= 0.99978f;
            if (fsu.scrub_rate < 0.22f) fsu.scrub_rate = 1.35f;
            fsu.scrub_pos += fsu.scrub_rate;
            if (fsu.scrub_pos >= (float)FSU_LEN) fsu.scrub_pos -= (float)FSU_LEN;
            float s0 = fsu_read_frac(fsu.scrub_pos);
            fx_sig = disperser_step(s0, clampf(disp_coef + 0.08f, 0.5f, 0.91f), 0.55f);
        }

        /* Blend dry / wet glitch mix (except IWISH which is always 100% frozen pitch when held) */
        float y = iw_on ? fx_sig : (live_src + (fx_sig - live_src) * P.wet_mix);

        /* Optional global Overdrive / Grit (AMP toggle) with gain compensation */
        if (P.grit_on && !iw_on) {
            float g = 1.0f + 1.15f * P.drive_amt;
            y = jt_softclip(y * g) * 0.80f;
        }

        /* 16 kHz Bode Hilbert Spiral Feedback (runs every other sample) */
        if (spiral_active) {
            float sp_wet;
            if (fsu.hilb_alt ^= 1) {
                fsu.hilb_half_in = y;
                sp_wet = 0.5f * (fsu.hilb_wet_prev + fsu.hilb_wet_now);
            } else {
                fsu.hilb_wet_prev = fsu.hilb_wet_now;
                fsu.hilb_wet_now = hilbert_step_16k(0.5f * (fsu.hilb_half_in + y), sp_hz, sp_fb);
                sp_wet = fsu.hilb_wet_prev;
            }
            y = y * (1.0f - 0.35f * sp_mix) + sp_wet * sp_mix;
        }

        /* Output DC blocker + master softclip (dynamic punch, peak in 0.75..0.91) */
        float dc = y - fsu.out_dc_x + 0.995f * fsu.out_dc_y;
        fsu.out_dc_x = y;
        fsu.out_dc_y = dc;

        float final_y = jt_softclip(dc * 0.96f);
        int16_t s16 = (int16_t)(final_y * 29600.0f);
        out[i] = s16;

        /* Capture scope snapshot for Geometer alien OLED display (4:1 -> 16 ms span) */
        if (fsu.scope_capturing) {
            if ((i & 3) == 0) {
                scope_buf[fsu.scope_idx++] = s16;
                if (fsu.scope_idx >= SCOPE_LEN) {
                    fsu.scope_capturing = 0;
                    scope_ready = 1;
                }
            }
        }
    }
}

/* ---- drawing helpers ---- */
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

/* Draw the signature Geometer-style angular polygonized alien waveform! */
static void draw_geometer_wave(int8_t active_pad, bool iw_on, uint32_t ms) {
    const int y_mid = 17;
    const int y_top = 9;
    const int y_bot = 25;

    /* Choose polygon landmark stride based on active FX for unmistakable visual identity */
    int stride = 6;
    bool mark_vertices = false;
    bool invert_x = false;
    bool shard_echo = false;

    if (iw_on) {
        stride = 4;                         /* tight resonant sine-teeth */
        mark_vertices = true;
    } else if (active_pad >= 0 && active_pad <= 3) {
        stride = 5 + (active_pad * 2);      /* angular stepped buffer-override slices */
        mark_vertices = true;
    } else if (active_pad == 10 || active_pad == 11) {
        stride = 10;                        /* dramatic wide Geometer polygon shards */
        mark_vertices = true;
    } else if (active_pad == 8 || active_pad == 9) {
        stride = 6;
        invert_x = true;                    /* flipped reverse waveform */
    } else if (active_pad == 12 || active_pad == 13) {
        stride = 7;
        shard_echo = true;                  /* spiral twin-trace echo */
        mark_vertices = true;
    } else if (active_pad == 14 || active_pad == 15) {
        stride = 5;
        shard_echo = true;
    }

    /* Subtle slice bracket ticks in background when slicing or freezing */
    if (iw_on || (active_pad >= 0 && active_pad <= 5)) {
        int slice_w = iw_on ? 16 : (64 >> (active_pad & 3));
        if (slice_w < 8) slice_w = 8;
        for (int bx = slice_w; bx < 128; bx += slice_w) {
            jt_oled_pixel(bx, y_top, true);
            jt_oled_pixel(bx, y_bot, true);
        }
    }

    /* Extract alternating peak/valley landmarks per stride for razor-sharp Geometer shards */
    int prev_x = 0, prev_y = y_mid;
    int prev_val = 0;
    bool first = true;

    scope_lock = 1;
    int max_amp = 7000;
    for (int i = 0; i < SCOPE_LEN; i++) {
        int av = scope_buf[i] < 0 ? -scope_buf[i] : scope_buf[i];
        if (av > max_amp) max_amp = av;
    }

    for (int x = 0; x < 128; x += stride) {
        int best_i = x;
        int best_val = 0;
        int best_diff = -1;
        int end = x + stride;
        if (end > SCOPE_LEN) end = SCOPE_LEN;

        for (int i = x; i < end; i++) {
            int idx = invert_x ? (SCOPE_LEN - 1 - i) : i;
            int v = scope_buf[idx];
            int diff = v - prev_val;
            if (diff < 0) diff = -diff;
            if (diff > best_diff) {
                best_diff = diff;
                best_val = v;
                best_i = i;
            }
        }

        int best_abs = best_val < 0 ? -best_val : best_val;
        /* Map sample [-max_amp..+max_amp] cleanly to [y_top..y_bot] */
        int py = y_mid - (best_val * 7) / max_amp;
        if (py < y_top) py = y_top;
        if (py > y_bot) py = y_bot;
        int px = best_i;

        if (!first) {
            jt_oled_line(prev_x, prev_y, px, py, true);
            if (shard_echo) {
                int off = (active_pad == 13) ? 2 : -2;
                int ey0 = prev_y + off, ey1 = py + off;
                if (ey0 >= y_top && ey0 <= y_bot && ey1 >= y_top && ey1 <= y_bot)
                    jt_oled_pixel((prev_x + px) / 2, (ey0 + ey1) / 2, true);
            }
        }
        if (mark_vertices && best_abs > (max_amp / 3)) {
            /* Bright Geometer landmark diamond at angular vertices */
            jt_oled_pixel(px, py - 1 >= y_top ? py - 1 : py, true);
            jt_oled_pixel(px, py + 1 <= y_bot ? py + 1 : py, true);
            if (px > 0) jt_oled_pixel(px - 1, py, true);
            if (px < 127) jt_oled_pixel(px + 1, py, true);
        }

        prev_x = px;
        prev_y = py;
        prev_val = best_val;
        first = false;
    }
    if (prev_x < 127) jt_oled_line(prev_x, prev_y, 127, y_mid, true);
    scope_ready = 0;
    scope_lock = 0;

    /* Pause freeze indicator: pulsing crosshair corners */
    if (!playing && ((ms / 250u) & 1u)) {
        jt_oled_line(0, y_top, 4, y_top, true);
        jt_oled_line(0, y_top, 0, y_top + 4, true);
        jt_oled_line(123, y_bot, 127, y_bot, true);
        jt_oled_line(127, y_bot - 4, 127, y_bot, true);
    }
}

static void draw_play(uint32_t ms, uint16_t stable, const char *toast) {
    char top[18], *p = top, *end = top + sizeof top - 1;
    int8_t ap = ui_pad;
    bool iw = (ui_iwish_active != 0);

    /* Top bar: active FX or mode/source + live badges */
    if (toast) {
        jt_oled_text(0, 0, toast);
    } else if (iw) {
        int n = ui_iwish_note;
        p = append_str(p, "I WISH ", end);
        p = append_str(p, NOTE_NAME[n % 12], end);
        append_int(p, (n / 12) - 1, end);
        jt_oled_text(0, 0, top);
        if (cfg.grit_on) jt_oled_text(96, 0, "GRIT");
    } else if (ap >= 0 && ap < 16) {
        if (ap <= 3) {
            int d = (int)(ui_bo_div_now + 0.5f);
            p = append_str(p, "OVERRD /", end);
            append_int(p, d, end);
            jt_oled_text(0, 0, top);
        } else {
            jt_oled_text(0, 0, PAD_LABEL[ap]);
        }
        /* Right badge: BPM or active flags */
        p = top;
        if (cfg.bo_lfo_on && ap <= 3) append_str(p, "LFO", end);
        else if (cfg.spiral_on) append_str(p, "SPR", end);
        else append_int(p, cfg.bpm, end);
        jt_oled_text(104, 0, top);
    } else {
        p = append_str(p, !playing ? "FRZ " : (cfg.mode == MODE_IWISH ? "IW " : "GL "), end);
        append_str(p, SRC_NAME[cfg.source], end);
        jt_oled_text(0, 0, top);

        /* Status letters + BPM on right */
        char badge[8];
        int bi = 0;
        if (cfg.bo_lfo_on) badge[bi++] = 'L';
        if (cfg.spiral_on) badge[bi++] = 'S';
        if (cfg.grit_on) badge[bi++] = 'G';
        if (cfg.arp_on) badge[bi++] = 'A';
        badge[bi] = 0;
        if (bi > 0) jt_oled_text(72, 0, badge);
        p = top;
        append_int(p, cfg.bpm, end);
        jt_oled_text(104, 0, top);
    }

    /* Middle: Geometer alien polygonized waveform */
    draw_geometer_wave(ap, iw, ms);

    /* Bottom: 16-step Glitch timeline + live touch key indicator (y = 28..31) */
    uint8_t step = cur_step;
    for (int k = 0; k < 16; k++) {
        int x = k * 8;
        bool is_step = playing && (k == (int)step);
        bool is_held = (stable & JT_KEYBOARD_BIT(k)) != 0;
        bool has_fx = cfg.arp_on && (cfg.seq[k] != GSLOT_DRY);

        if (is_held) {
            rect_fill(x, 27, 7, 5, true);
        } else if (is_step) {
            rect_fill(x, 28, 7, 4, true);
        } else if (has_fx) {
            rect_fill(x + 1, 29, 5, 3, true);
        } else {
            jt_oled_line(x + 1, 31, x + 5, 31, true);
        }
    }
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
        p = append_str(line, "SRC: ", end);
        append_str(p, SRC_NAME[cfg.source], end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 11, "TONE");
        draw_bar(42, 11, 86, 7, cfg.src_tone, owns[0] != 0);
        jt_oled_text(0, 21, "DRIV");
        draw_bar(42, 21, 86, 7, cfg.src_drive, owns[1] != 0);
        break;

    case BTN_LFO:
        p = append_str(line, "OVRD SM:", end);
        p = append_int(p, (int)(cfg.bo_smooth * 100.0f + 0.5f), end);
        append_str(p, "%", end);
        jt_oled_text(0, 0, line);
        jt_oled_text(104, 0, cfg.bo_lfo_on ? "LFO" : "OFF");
        jt_oled_text(0, 11, "SIZE");
        draw_bar(42, 11, 86, 7, cfg.bo_size, owns[0] != 0);
        jt_oled_text(0, 21, "DIV");
        draw_bar(42, 21, 86, 7, cfg.bo_div, owns[1] != 0);
        break;

    case BTN_FILTER: {
        int hz = (int)((cfg.shift_norm - 0.5f) * 300.0f);
        p = append_str(line, "SPR ", end);
        if (hz > 0) p = append_str(p, "+", end);
        p = append_int(p, hz, end);
        p = append_str(p, "Hz G:", end);
        append_int(p, (int)(cfg.geom_grit * 100.0f + 0.5f), end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 11, "SHFT");
        draw_bar(42, 11, 86, 7, cfg.shift_norm, owns[0] != 0);
        jt_oled_text(0, 21, "FDBK");
        draw_bar(42, 21, 86, 7, cfg.spiral_fb, owns[1] != 0);
        break;
    }

    case BTN_AMP:
        p = append_str(line, "IWISH OCT ", end);
        if (cfg.octave > 0) p = append_str(p, "+", end);
        append_int(p, cfg.octave, end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 11, "WET");
        draw_bar(42, 11, 86, 7, cfg.wet_mix, owns[0] != 0);
        jt_oled_text(0, 21, "GRIT");
        draw_bar(42, 21, 86, 7, cfg.drive_amt, owns[1] != 0);
        break;

    case BTN_ARP:
        p = append_str(line, "GLITCH ", end);
        p = append_int(p, cfg.bpm, end);
        append_str(p, " BPM", end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 9, "DENS");
        draw_bar(36, 9, 42, 6, cfg.arp_density, owns[0] != 0);
        jt_oled_text(82, 9, "SW");
        draw_bar(98, 9, 30, 6, cfg.swing, owns[1] != 0);
        /* 16-step editable glitch lane: height encodes FX slot */
        for (int k = 0; k < 16; k++) {
            int x = k * 8;
            uint8_t sl = cfg.seq[k];
            if (sl == GSLOT_DRY) {
                jt_oled_line(x + 1, 30, x + 5, 30, true);
            } else {
                int h = 3 + ((sl * 9) / GSLOTS);
                rect_fill(x + 1, 31 - h, 5, h, true);
            }
        }
        break;

    default:
        p = append_str(line, "MODE: ", end);
        append_str(p, cfg.mode == MODE_IWISH ? "I WISH" : "GLITCH", end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 12, "KEYS: FX / PITCH");
        jt_oled_text(0, 23, "HOLD SEL: SAVE");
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

/* Per-key debouncer: 2 hits to press, 3 empty reads to release */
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

int main(void) {
    uint8_t btn_held = 0, leds = 0xFF, ev[4];
    uint16_t touched = 0;
    int32_t enc_last;
    int anchor[2], owns[2] = {0, 0};
    float filter_knob[2] = {0.92f, 0.08f};  /* open analog filter on boot */
    int last_mod = -1;
    int active_btn = -1;
    uint32_t btn_down_ms = 0;
    bool btn_acted = false;
    bool sel_down = false, sel_acted = false;
    uint32_t sel_down_ms = 0;
    bool saving = false;
    uint32_t save_since = 0;
    uint32_t polled = 0;
    uint32_t toast_until = 0;
    static char toast_buf[18];
    bool seeded = false;
    /* External MIDI note stack (last-note priority for IWISH pitch freeze) */
    uint8_t midi_stack[16];
    int midi_count = 0;

    jt_init();
    jt_store_load(STORE_AT, STORE_TAG, &cfg, sizeof cfg);
    /* Sanity-clamp loaded config */
    if (cfg.source >= SOURCES) cfg.source = SRC_ACID;
    if (cfg.mode > MODE_IWISH) cfg.mode = MODE_GLITCH;
    if (cfg.bpm < 90 || cfg.bpm > 175) cfg.bpm = 138;
    if (cfg.octave < -1 || cfg.octave > 1) cfg.octave = 0;
    for (int i = 0; i < 16; i++)
        if (cfg.seq[i] >= GSLOTS) cfg.seq[i] = GSLOT_DRY;

    init_dsp();
    sync_params();
    jt_filter(920, 80);
    jt_audio_init(render);
    jt_usb_init();

    /* Settle inputs at startup so bogus first readings are ignored */
    for (int i = 0; i < 6; i++) { btn_held = read_buttons(); jt_delay_ms(8); }
    enc_last = jt_encoder();
    anchor[0] = jt_pot(JT_ADC_CUTOFF);
    anchor[1] = jt_pot(JT_ADC_RESONANCE);

    for (;;) {
        jt_delay_ms(4);
        uint32_t ms = samples / 32u;

        /* Incoming MIDI (USB or JT-4000M DIN socket) -> triggers IWISH pitch-freeze */
        while (jt_midi_get(ev)) {
            int kind = ev[0] & 0x0F;
            uint8_t d1 = ev[2], d2 = ev[3];
            if (kind == 9 && d2 > 0) {
                /* Remove duplicate if already present, push on top */
                for (int i = 0; i < midi_count; i++) {
                    if (midi_stack[i] == d1) {
                        for (int j = i; j < midi_count - 1; j++) midi_stack[j] = midi_stack[j + 1];
                        midi_count--;
                        break;
                    }
                }
                if (midi_count < 16) midi_stack[midi_count++] = d1;
                midi_iwish_note = (int8_t)d1;
            } else if (kind == 8 || (kind == 9 && d2 == 0)) {
                for (int i = 0; i < midi_count; i++) {
                    if (midi_stack[i] == d1) {
                        for (int j = i; j < midi_count - 1; j++) midi_stack[j] = midi_stack[j + 1];
                        midi_count--;
                        break;
                    }
                }
                midi_iwish_note = (midi_count > 0) ? (int8_t)midi_stack[midi_count - 1] : -1;
            } else if (kind == 0xB) {
                if (d1 == 74) filter_knob[0] = (float)d2 * (1.0f / 127.0f);
                else if (d1 == 71) filter_knob[1] = (float)d2 * (1.0f / 127.0f);
                else if (d1 == 123) { midi_count = 0; midi_iwish_note = -1; }
            }
        }

        /* Poll controls every ~8 ms (256 audio samples) */
        if (samples - polled >= 256u) {
            polled = samples;

            uint8_t now = read_buttons();
            uint8_t pressed = (uint8_t)(now & ~btn_held);
            uint8_t released = (uint8_t)(btn_held & ~now);
            btn_held = now;
            bool escape = (now & 1) && (now & 32);

            uint16_t stable = debounce_keys(jt_keyboard());
            uint16_t down = (uint16_t)(stable & ~touched);
            touched = stable;

            if (!seeded && (down || pressed)) {
                rng_state ^= samples ^ ((uint32_t)jt_pot(JT_ADC_CUTOFF) << 12) ^ jt_pot(JT_ADC_RESONANCE);
                if (!rng_state) rng_state = 0xA5A55A5Au;
                seeded = true;
            }

            /* Track held modifier button vs quick tap */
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
                                cfg.source = (uint8_t)((cfg.source + 1) % SOURCES);
                                sync_params();
                                tp = append_str(tp, "SRC: ", te);
                                append_str(tp, SRC_NAME[cfg.source], te);
                                break;
                            case BTN_LFO:
                                cfg.bo_lfo_on = !cfg.bo_lfo_on;
                                sync_params();
                                append_str(tp, cfg.bo_lfo_on ? "DIV LFO ON" : "DIV LFO OFF", te);
                                break;
                            case BTN_FILTER:
                                cfg.spiral_on = !cfg.spiral_on;
                                sync_params();
                                append_str(tp, cfg.spiral_on ? "SPIRAL FB ON" : "SPIRAL FB OFF", te);
                                break;
                            case BTN_AMP:
                                cfg.grit_on = !cfg.grit_on;
                                sync_params();
                                append_str(tp, cfg.grit_on ? "IWISH GRIT ON" : "IWISH GRIT OFF", te);
                                break;
                            case BTN_ARP:
                                cfg.arp_on = !cfg.arp_on;
                                sync_params();
                                append_str(tp, cfg.arp_on ? "AUTO-GLITCH ON" : "AUTO-GLITCH OFF", te);
                                break;
                            case BTN_SETTINGS:
                                cfg.mode = (cfg.mode == MODE_GLITCH) ? MODE_IWISH : MODE_GLITCH;
                                sync_params();
                                append_str(tp, cfg.mode == MODE_IWISH ? "MODE: I WISH" : "MODE: GLITCH", te);
                                break;
                            }
                            toast_until = ms + 700u;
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

            /* SELECT press: tap = PLAY/PAUSE; SETTINGS + hold SELECT (1 s) = save EEPROM */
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
                    playing = !playing;
                    append_str(toast_buf, playing ? "SOURCE PLAY" : "BUFFER FROZEN", toast_buf + sizeof toast_buf - 1);
                    toast_until = ms + 650u;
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
                    append_str(toast_buf, ok ? "SETTINGS SAVED" : "SAVE FAILED", toast_buf + sizeof toast_buf - 1);
                    toast_until = ms + 900u;
                    saving = false;
                }
            }

            /* SELECT encoder turn (8 counts per click, keep remainder) */
            int steps = (int)((jt_encoder() - enc_last) / 8);
            if (steps) {
                enc_last += steps * 8;
                if (mod < 0) {
                    select_scrub = clampf(select_scrub + 0.08f * (float)steps, -1.0f, 1.0f);
                } else {
                    btn_acted = true;
                    switch (mod) {
                    case BTN_OSC:
                        cfg.source = (uint8_t)(((int)cfg.source + steps % SOURCES + SOURCES) % SOURCES);
                        break;
                    case BTN_LFO:
                        cfg.bo_smooth = clampf(cfg.bo_smooth + 0.06f * (float)steps, 0.0f, 1.0f);
                        break;
                    case BTN_FILTER:
                        cfg.geom_grit = clampf(cfg.geom_grit + 0.06f * (float)steps, 0.0f, 1.0f);
                        break;
                    case BTN_AMP: {
                        int oct = cfg.octave + steps;
                        cfg.octave = (int8_t)(oct < -1 ? -1 : oct > 1 ? 1 : oct);
                        break;
                    }
                    case BTN_ARP: {
                        int bpm = (int)cfg.bpm + steps * 2;
                        cfg.bpm = (uint8_t)(bpm < 90 ? 90 : bpm > 175 ? 175 : bpm);
                        break;
                    }
                    case BTN_SETTINGS:
                        cfg.mode = (cfg.mode == MODE_GLITCH) ? MODE_IWISH : MODE_GLITCH;
                        break;
                    }
                    sync_params();
                }
            }

            /* Knobs with takeover on page/modifier change */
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
                    case BTN_OSC:    if (i == 0) cfg.src_tone = v; else cfg.src_drive = v; break;
                    case BTN_LFO:    if (i == 0) cfg.bo_size = v; else cfg.bo_div = v; break;
                    case BTN_FILTER: if (i == 0) cfg.shift_norm = v; else cfg.spiral_fb = v; break;
                    case BTN_AMP:    if (i == 0) cfg.wet_mix = v; else cfg.drive_amt = v; break;
                    case BTN_ARP:    if (i == 0) cfg.arp_density = v; else cfg.swing = v; break;
                    default:         params_dirty = false; break;
                    }
                }
            }
            if (params_dirty) sync_params();

            /* Analog filter: always direct, full self-oscillating resonance range */
            jt_filter((uint16_t)(filter_knob[0] * 1000.0f), (uint16_t)(filter_knob[1] * 1000.0f));

            /* Touch keys: modifier selection or live GLITCH pads / IWISH pitch freeze */
            if (mod >= 0) {
                manual_pad = -1;
                manual_iwish_note = -1;
                int k = jt_keyboard_lowest(down);
                if (k >= 0) {
                    btn_acted = true;
                    if (mod == BTN_OSC && k < SOURCES) {
                        cfg.source = (uint8_t)k;
                        sync_params();
                    } else if (mod == BTN_ARP) {
                        cfg.seq[k] = (uint8_t)((cfg.seq[k] + 1u) % GSLOTS);
                        sync_params();
                    }
                }
            } else {
                /* Pick highest held key for smooth sliding melodies & responsive pads */
                int k = -1;
                for (int i = 15; i >= 0; i--) {
                    if (stable & JT_KEYBOARD_BIT(i)) { k = i; break; }
                }
                if (cfg.mode == MODE_GLITCH) {
                    manual_pad = (int8_t)k;
                    manual_iwish_note = -1;
                } else {
                    manual_pad = -1;
                    manual_iwish_note = (k >= 0) ? (int8_t)(47 + k + cfg.octave * 12) : -1;
                }
            }

            /* Button lights */
            uint8_t want = 0;
            if (mod >= 0) {
                want = (uint8_t)(1u << mod);
            } else {
                if (playing && !beat_flash) want |= JT_LED_OSC;
                beat_flash = 0;
                if (cfg.bo_lfo_on) want |= JT_LED_LFO;
                if (cfg.spiral_on || ui_pad == 12 || ui_pad == 13) want |= JT_LED_FILTER;
                if (cfg.grit_on) want |= JT_LED_AMP;
                if (cfg.arp_on) want |= JT_LED_ARP;
                if (cfg.mode == MODE_IWISH || ui_iwish_active) want |= JT_LED_SETTINGS;
            }
            if (want != leds) { leds = want; jt_leds(leds); }

            /* Draw OLED */
            jt_oled_clear();
            if (mod >= 0) {
                int pct = saving ? (int)((ms - save_since) * 100u / SAVE_HOLD_MS) : -1;
                draw_modifier(mod, owns, pct);
            } else {
                const char *toast = (ms < toast_until) ? toast_buf : 0;
                draw_play(ms, stable, toast);
            }
            jt_oled_flush();
        }
    }
}
