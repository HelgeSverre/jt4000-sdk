/* Bioswarm: an alien forest & insect physical modeler for the JT-4000.
 *
 * Three bio-acoustic physical/noise engines feed a Bode Hilbert frequency shifter, a 16 kHz
 * forest canopy reverb, and the synth's real analog resonant lowpass filter:
 *   FAUNA   - 5-segment Kelly-Lochbaum vocal tract + nonlinear mass-spring glottis (6 species)
 *   SYNSECT - dual impulse-clocked wing-stridulation swarm driving 4 high-Q chitin SVFs
 *   CHIMERA - zero-oscillator white noise into 3 pitch-tracked ultra-resonant bandpass filters
 *   SWARM   - hybrid forest: CHIMERA haunted wind + SYNSECT insects + FAUNA creature calls
 *
 *   touch keys         play the active engine across the selected mystical scale
 *   SELECT turn        continuously morph creature throat / insect body / wind intervals
 *   SELECT tap         trigger a randomized alien creature call
 *   CUTOFF, RESONANCE  hardware analog filter (once moved; full self-oscillation range)
 *
 *   OSC      tap: cycle engine (FAUNA, SYNSECT, CHIMERA, SWARM)
 *            hold + key 1..6: pick FAUNA species (BIRD, FROG, WORM, HOWL, ALIEN, CLICK)
 *            hold + knobs: throat size, glottal grit/breath | SELECT: cycle engine
 *   LFO      tap: toggle S&H articulation on / off
 *            hold + knobs: articulation rate, depth | SELECT: pitch glide (0..100%)
 *   FILTER   tap: toggle Bode alien frequency shifter on / off
 *            hold + knobs: Bode shift (-120..+120 Hz), reverb mix | SELECT: reverb size
 *   AMP      tap: toggle sustain/drone vs call envelope
 *            hold + knobs: attack/swell, release | SELECT: octave (-1..+1)
 *   ARP      tap: toggle autonomous Alien Forest Ecosystem on / off
 *            hold + knobs: ecosystem density, chaos/mutation | SELECT: tempo (50..180 BPM)
 *   SETTINGS tap: cycle scale (HIJAZ, HIRA, WHOLE, CHROM)
 *            hold + key 1..4: pick scale directly
 *            hold SETTINGS + hold SELECT (1 s): save settings to EEPROM
 *
 * USB MIDI and the JT-4000M MIDI socket trigger creature calls (Note On/Off), control
 * cutoff (CC 74), resonance (CC 71), articulation depth (CC 1), and release (CC 123).
 */
#include "jt4000.h"
#include "jt_dsp.h"

#define SR ((float)JT_SAMPLE_RATE)
#define BLOCK_SR (SR / (float)JT_AUDIO_BLOCK)
#define KEYS 16
#define KL_SEGS 6                           /* 6 tube segments = 5 Kelly-Lochbaum junctions */
#define KL_BUF 16                           /* per-segment delay ring (power of 2) */
#define KL_MASK (KL_BUF - 1)
#define STORE_AT 0x0A00
#define STORE_TAG JT_TAG('B', 'I', 'O', 'S')
#define SAVE_HOLD_MS 1000u

enum { BTN_OSC, BTN_LFO, BTN_FILTER, BTN_AMP, BTN_ARP, BTN_SETTINGS, BTNS };
enum { ENG_FAUNA, ENG_SYNSECT, ENG_CHIMERA, ENG_SWARM, ENGINES };
enum { SP_BIRD, SP_FROG, SP_WORM, SP_HOWL, SP_ALIEN, SP_CLICK, SPECIES };
enum { SC_HIJAZ, SC_HIRA, SC_WHOLE, SC_CHROM, SCALES };

static const char *const ENG_NAME[ENGINES] = {"FAUNA", "SYNSECT", "CHIMERA", "SWARM"};
static const char *const SP_NAME[SPECIES] = {"BIRD", "FROG", "WORM", "HOWL", "ALIEN", "CLICK"};
static const char *const SYN_NAME[SPECIES] = {"CRICK", "CICAD", "BEETL", "MANTI", "WASP", "TERMI"};
static const char *const CHIM_NAME[SPECIES] = {"FIFTH", "TRITN", "PHRYG", "MIN7", "MIST", "UFO"};
static const char *const SCALE_NAME[SCALES] = {"HIJAZ", "HIRA", "WHOLE", "CHROM"};

/* Scale interval tables */
static const uint8_t SC_HIJAZ_T[7] = {0, 1, 4, 5, 7, 8, 10};
static const uint8_t SC_HIRA_T[5]  = {0, 2, 3, 7, 8};
static const uint8_t SC_WHOLE_T[6] = {0, 2, 4, 6, 8, 10};

/* ---- 6 morphable alien species profiles ---- */
typedef struct {
    float k_base[5];                        /* resting reflection coefficients [-0.85..+0.85] */
    float k_peak[5];                        /* articulated reflection coefficients */
    float len_mul;                          /* relative vocal tract length */
    float pitch_off;                        /* semitone register offset */
    float pitch_env;                        /* syllable pitch contour (semitones) */
    float syll_hz;                          /* syllable trill/articulation rate */
    float grit_bias;                        /* natural reed/breath bias */
} fauna_spec_t;

static const fauna_spec_t FAUNA_SPECS[SPECIES] = {
    /* BIRD: compact bright syrinx, rapid upward chirp */
    {{ 0.62f, -0.45f,  0.54f, -0.36f,  0.42f},
     { 0.22f,  0.48f, -0.58f,  0.44f, -0.52f}, 0.44f, +10.0f, +7.5f, 15.0f, 0.22f},
    /* FROG: resonant throat sac swelling into pinched mouth */
    {{-0.70f, -0.28f,  0.66f,  0.44f, -0.38f},
     {-0.32f,  0.54f,  0.72f, -0.52f,  0.30f}, 1.04f,  -6.0f, -4.5f, 21.0f, 0.72f},
    /* WORM: deep undulating subterranean tunnel */
    {{-0.58f,  0.60f, -0.56f,  0.52f, -0.48f},
     { 0.54f, -0.60f,  0.58f, -0.46f,  0.40f}, 1.56f, -12.0f, -7.5f,  6.2f, 0.80f},
    /* HOWL: open nocturnal canopy spirit tube */
    {{ 0.34f,  0.40f, -0.24f, -0.46f,  0.56f},
     {-0.40f,  0.18f,  0.44f, -0.20f, -0.58f}, 1.24f,   0.0f, +5.0f,  4.0f, 0.30f},
    /* ALIEN: dramatic vowel-flipping extraterrestrial talker */
    {{-0.74f,  0.68f, -0.64f,  0.66f, -0.54f},
     { 0.70f, -0.66f,  0.72f, -0.60f,  0.62f}, 0.88f,  +2.0f, +10.5f, 11.0f, 0.46f},
    /* CLICK: tight echolocation cavity snaps */
    {{ 0.78f, -0.74f,  0.72f, -0.68f,  0.66f},
     {-0.68f,  0.72f, -0.74f,  0.62f, -0.58f}, 0.54f,  +4.0f, -13.0f, 26.0f, 0.86f},
};

/* Synsect chitin body ratios (4 modes), register multiplier, and base stridulation Hz */
static const float SYN_RATIOS[SPECIES][4] = {
    {1.00f, 1.48f, 2.09f, 3.12f},           /* CRICKET */
    {1.00f, 1.21f, 1.83f, 2.74f},           /* CICADA */
    {1.00f, 1.62f, 2.41f, 3.85f},           /* BEETLE */
    {1.00f, 1.33f, 2.67f, 4.05f},           /* MANTIS */
    {1.00f, 1.13f, 1.94f, 3.41f},           /* WASP */
    {1.00f, 1.77f, 2.91f, 4.42f},           /* TERMITE */
};
static const float SYN_BASE_MUL[SPECIES] = {2.4f, 3.1f, 1.35f, 2.7f, 2.0f, 1.75f};
static const float SYN_STRID_HZ[SPECIES] = {46.0f, 112.0f, 24.0f, 72.0f, 138.0f, 32.0f};

/* Chimera triple-bandpass harmonic/eerie intervals */
static const float CHIM_RATIOS[SPECIES][3] = {
    {1.000f, 1.498f, 2.000f},               /* FIFTH: open haunted wind */
    {1.000f, 1.414f, 2.000f},               /* TRITONE: dark psy ghost */
    {1.000f, 1.059f, 1.498f},               /* PHRYGIAN: Goa desert wind */
    {1.000f, 1.189f, 1.782f},               /* MIN7: eerie forest choir */
    {1.000f, 1.335f, 2.245f},               /* MIST: suspended crystalline */
    {1.000f, 1.260f, 1.587f},               /* UFO: augmented alien canopy */
};

/* Olli Niemitalo 8-allpass (4 per branch) Hilbert transformer coefficients (c = a^2).
 * Each stage is H(z) = (c + z^-2) / (1 + c * z^-2); branch B has an extra 1-sample delay
 * for 90 deg phase separation across ~32 Hz..15.9 kHz at 32 kHz sample rate. */
static const float HILB_A[4] = {0.47940087f, 0.87621849f, 0.97659759f, 0.99749926f};
static const float HILB_B[4] = {0.16175850f, 0.73302893f, 0.94534970f, 0.99059756f};

/* ---- persistent settings (saved to EEPROM at 0x0A00) ---- */
typedef struct {
    uint8_t engine;
    uint8_t scale;
    uint8_t artic_on;
    uint8_t bode_on;
    uint8_t drone_mode;
    int8_t octave;
    uint8_t bpm;
    uint8_t _pad;
    float morph;                            /* 0.0 .. 6.0 cyclic across 6 profiles */
    float throat_size;                      /* OSC knob 0: 0..1 */
    float grit;                             /* OSC knob 1: 0..1 */
    float artic_rate;                       /* LFO knob 0: 0..1 */
    float artic_depth;                      /* LFO knob 1: 0..1 */
    float glide;                            /* LFO + SELECT: 0..1 */
    float bode_shift;                       /* FILTER knob 0: 0..1 -> -120..+120 Hz */
    float rev_mix;                          /* FILTER knob 1: 0..1 */
    float rev_size;                         /* FILTER + SELECT: 0..1 */
    float attack;                           /* AMP knob 0: 0..1 */
    float release;                          /* AMP knob 1: 0..1 */
    float eco_density;                      /* ARP knob 0: 0..1 */
    float eco_chaos;                        /* ARP knob 1: 0..1 */
} cfg_t;

static cfg_t cfg = {
    .engine = ENG_FAUNA,
    .scale = SC_HIJAZ,
    .artic_on = 1,
    .bode_on = 1,
    .drone_mode = 0,
    .octave = 0,
    .bpm = 112,
    .morph = 4.0f,                          /* ALIEN */
    .throat_size = 0.50f,
    .grit = 0.45f,
    .artic_rate = 0.44f,
    .artic_depth = 0.58f,
    .glide = 0.28f,
    .bode_shift = 0.64f,                    /* ~+15 Hz alien shift */
    .rev_mix = 0.38f,
    .rev_size = 0.68f,
    .attack = 0.16f,
    .release = 0.46f,
    .eco_density = 0.58f,
    .eco_chaos = 0.48f,
};

/* ---- maths & string helpers (no C stdlib) ---- */
static inline float clampf(float x, float lo, float hi) {
    return x < lo ? lo : (x > hi ? hi : x);
}

static inline float absf(float x) {
    return x < 0.0f ? -x : x;
}

static inline float wrap01(float p) {
    int i = (int)p;
    p -= (float)i;
    if (p < 0.0f) p += 1.0f;
    if (p >= 1.0f) p -= 1.0f;
    return p;
}

static inline float fast_sin(float p) {
    return jt_sin(wrap01(p));
}

static float bode_shift_hz(float norm) {
    float u = norm * 2.0f - 1.0f;           /* -1..+1 */
    return u * (25.0f + 95.0f * absf(u));   /* -120..+120 Hz, finer around center */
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

/* Custom SVF coefficient setup allowing narrow Chimera bandwidths down to k = 0.022 */
static void svf_set_k(jt_svf_t *f, float hz, float k_damp, float rate) {
    float x = 3.14159265f * hz / rate;
    if (x > 1.22f) x = 1.22f;
    if (x < 0.002f) x = 0.002f;
    float x2 = x * x;
    float g = x * (1.0f + x2 * (0.33333333f + x2 * (0.13333333f + x2 * 0.05396825f)));
    f->k = clampf(k_damp, 0.022f, 1.8f);
    f->a1 = 1.0f / (1.0f + g * (g + f->k));
    f->a2 = g * f->a1;
    f->a3 = g * f->a2;
}

/* ---- shared audio/UI state ---- */
static volatile uint32_t samples;
static volatile uint32_t rng_state = 0x2468ACE1u;
static volatile uint8_t eco_on;
static volatile uint8_t key_notes[KEYS];
static volatile float k_live[5];            /* live modulated reflection coeffs for OLED */
static volatile float master_env;           /* 0..1 audio energy */
static volatile float glot_env_vis;         /* 0..1 glottal/eye aperture */
static volatile float syn_burst_vis;        /* 0..1 insect chirp burst energy */
static volatile float chim_vis[3];          /* 0..1 triple-peak spectral mist levels */
static volatile float lfo_vis;              /* -1..1 live articulation LFO for eye pupil */
static volatile uint8_t call_flash;         /* LED pulse on creature call */
static volatile uint8_t eco_pulse;          /* LED pulse on ecosystem spawn */

/* Fast xorshift32 PRNG (-1..+1) */
static inline float fast_noise(void) {
    uint32_t x = rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_state = x;
    return (float)(int32_t)x * (1.0f / 2147483648.0f);
}

static inline uint32_t fast_u32(void) {
    uint32_t x = rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_state = x;
    return x;
}

/* ---- voice & DSP state (modified in render() or under jt_irq_off) ---- */
static struct {
    float target_note;                      /* target MIDI note */
    float cur_note;                         /* pitch-glided MIDI note */
    float vel;                              /* call velocity 0.25..1.0 */
    float morph_off;                        /* per-call species mutation offset */
    float pitch_kick;                       /* per-call pitch contour bias */
    uint8_t gate;                           /* key/MIDI gate active */
    uint8_t call_mode;                      /* 1 = one-shot call (SELECT tap or ecosystem) */
    int32_t call_hold;                      /* remaining hold samples for one-shot call */
    jt_env_t amp_env;
    jt_env_t artic_env;
} V;

/* FAUNA: 5-segment Kelly-Lochbaum vocal tract + nonlinear mass-spring glottis */
static struct {
    float fwd[KL_SEGS][KL_BUF];
    float bwd[KL_SEGS][KL_BUF];
    uint8_t w;
    float glot_ph;
    float ms_x, ms_v;                       /* mass-spring glottal membrane */
    float breath_lp;
    float lip_lp;
    float dc_x, dc_y;
    float syll_ph;
    float throat_fb;
} fauna;

/* SYNSECT: dual impulse-clocked alien insect swarm + 4 chitin SVFs */
static struct {
    float imp1_ph, imp2_ph;
    float burst_ph, sub_ph;
    float click1, click2;
    float burst_env;
    jt_svf_t chitin[4];
} synsect;

/* CHIMERA: zero-oscillator white-noise triple resonant bandpass */
static struct {
    jt_svf_t bp[3];
    float lfo1_ph, lfo2_ph;
    float lp_noise;
} chimera;

/* Bode Hilbert frequency shifter */
typedef struct {
    float x1, x2, y1, y2;
} ap2_t;

static struct {
    ap2_t a[4];
    ap2_t b[4];
    float b_delay;
    float ph;
    float mix;                              /* smooth 0..1 enable crossfade */
} bode;

/* Articulation LFO + S&H */
static struct {
    float lfo_ph;
    float sh_ph;
    float sh_val;
    float sh_smooth;
    float sh_k[5];
} artic;

/* Autonomous Forest Ecosystem scheduler */
static struct {
    int32_t next_fauna;
    int32_t next_syn;
    int32_t next_wind;
    float syn_boost;
    float wind_note;
    float wind_swell;
} eco;

static jt_reverb_t reverb;

/* Precomputed block parameters synced from main loop */
static struct {
    uint8_t engine;
    uint8_t artic_on;
    uint8_t bode_on;
    uint8_t drone_mode;
    float morph;
    float throat_size;
    float grit;
    float artic_rate_hz;
    float artic_depth;
    float glide_coeff;
    float bode_hz;
    float rev_mix;
    float eco_density;
    float eco_chaos;
    float beat_samples;
} P;

static void sync_params(void) {
    P.engine = cfg.engine;
    P.artic_on = cfg.artic_on;
    P.bode_on = cfg.bode_on;
    P.drone_mode = cfg.drone_mode;
    P.morph = cfg.morph;
    P.throat_size = cfg.throat_size;
    P.grit = cfg.grit;
    P.artic_rate_hz = 0.8f + 18.0f * cfg.artic_rate * cfg.artic_rate;
    P.artic_depth = cfg.artic_depth;
    /* Glide time 3 ms .. 320 ms at block rate (500 Hz) */
    float glide_ms = 3.0f + 320.0f * cfg.glide * cfg.glide;
    P.glide_coeff = 1.0f / (1.0f + glide_ms * BLOCK_SR * (1.0f / 3000.0f));
    P.bode_hz = bode_shift_hz(cfg.bode_shift);
    P.rev_mix = cfg.rev_mix * 0.88f;
    P.eco_density = cfg.eco_density;
    P.eco_chaos = cfg.eco_chaos;
    P.beat_samples = SR * 60.0f / (float)cfg.bpm;

    reverb.decay = 0.25f + 0.70f * cfg.rev_size;
    reverb.damp = 0.28f;

    float atk_ms = 4.0f + 460.0f * cfg.attack * cfg.attack;
    float rel_ms = 45.0f + 1650.0f * cfg.release * cfg.release;
    jt_irq_off();
    jt_env_set(&V.amp_env, SR, atk_ms, 180.0f, 0.82f, rel_ms);
    jt_env_set(&V.artic_env, BLOCK_SR, 6.0f + 90.0f * cfg.attack, 140.0f + 380.0f * cfg.release, 0.15f, 160.0f);
    jt_irq_on();
}

static void rebuild_scale(void) {
    uint8_t notes[KEYS];
    int oct = cfg.octave * 12;
    int base = 48 + oct;                    /* C3 + octave */
    for (int k = 0; k < KEYS; k++) {
        int p;
        switch (cfg.scale) {
        case SC_HIJAZ:
            p = base + (k / 7) * 12 + SC_HIJAZ_T[k % 7];
            break;
        case SC_HIRA:
            p = base + (k / 5) * 12 + SC_HIRA_T[k % 5];
            break;
        case SC_WHOLE:
            p = base + (k / 6) * 12 + SC_WHOLE_T[k % 6];
            break;
        default:                            /* SC_CHROM: B2..D4 + octave */
            p = 47 + k + oct;
            break;
        }
        if (p < 28) p = 28;
        if (p > 96) p = 96;
        notes[k] = (uint8_t)p;
    }
    jt_irq_off();
    for (int k = 0; k < KEYS; k++) key_notes[k] = notes[k];
    jt_irq_on();
}

/* Trigger a creature / insect / wind note. Call from render() or with interrupts off. */
static void trigger_note(float midi_note, float vel, bool one_shot, int32_t hold_samples,
                         float morph_off, float pitch_kick) {
    bool was_idle = (V.amp_env.level < 0.02f && !V.gate);
    V.target_note = clampf(midi_note, 24.0f, 100.0f);
    if (was_idle) V.cur_note = V.target_note;
    V.vel = clampf(vel, 0.25f, 1.0f);
    V.morph_off = morph_off;
    V.pitch_kick = pitch_kick;
    V.gate = 1;
    V.call_mode = one_shot ? 1 : 0;
    V.call_hold = hold_samples;
    jt_env_gate(&V.amp_env, true);
    jt_env_gate(&V.artic_env, true);
    /* Refresh S&H throat scatter on new syllable */
    for (int j = 0; j < 5; j++) artic.sh_k[j] = fast_noise();
    synsect.burst_env = 1.0f;
    call_flash = 1;
}

static void trigger_random_call(float chaos) {
    uint32_t r = fast_u32();
    int k = (int)(r % KEYS);
    float note = (float)key_notes[k];
    float vel = 0.68f + 0.30f * ((float)((r >> 8) & 255u) * (1.0f / 255.0f));
    int32_t hold = (int32_t)(SR * (0.14f + 0.36f * ((float)((r >> 16) & 255u) * (1.0f / 255.0f))));
    float moff = fast_noise() * (0.4f + 2.2f * chaos);
    float pkick = fast_noise() * (2.5f + 9.0f * chaos);
    trigger_note(note, vel, true, hold, moff, pkick);
}

/* Interpolate two cyclic species indices from morph in [0, SPECIES) */
static void morph_indices(float m, int *i0, int *i1, float *frac) {
    while (m < 0.0f) m += (float)SPECIES;
    while (m >= (float)SPECIES) m -= (float)SPECIES;
    int a = (int)m;
    if (a < 0) a = 0;
    if (a >= SPECIES) a = SPECIES - 1;
    *i0 = a;
    *i1 = (a + 1) % SPECIES;
    *frac = m - (float)a;
}

static inline float read_seg(const float *buf, uint8_t w, float delay) {
    int d0 = (int)delay;
    float frac = delay - (float)d0;
    float a = buf[(w - (uint8_t)d0) & KL_MASK];
    float b = buf[(w - (uint8_t)(d0 + 1)) & KL_MASK];
    return a + (b - a) * frac;
}

static inline float run_ap2(ap2_t *st, float c, float x) {
    float y = c * (x - st->y2) + st->x2;
    st->x2 = st->x1;
    st->x1 = x;
    st->y2 = st->y1;
    st->y1 = y;
    return y;
}

/* ---- audio render interrupt (64 samples = 2 ms) ---- */
static void render(int16_t *out, int n) {
    static float wet_now, wet_prev, half_in;
    static int alt;

    /* 1. Autonomous Forest Ecosystem scheduler (clocked from samples) */
    if (eco_on) {
        eco.next_fauna -= n;
        if (eco.next_fauna <= 0) {
            /* Only spawn a new autonomous call if user isn't holding a key */
            if (!V.gate || V.call_mode) {
                trigger_random_call(P.eco_chaos);
                eco_pulse = 1;
            }
            float dens = 0.20f + 0.80f * P.eco_density;
            float base_gap = P.beat_samples * (2.6f - 2.1f * dens);
            float jitter = 0.45f + 1.15f * (0.5f + 0.5f * fast_noise()) * (0.4f + 0.8f * P.eco_chaos);
            eco.next_fauna = (int32_t)clampf(base_gap * jitter, SR * 0.14f, SR * 4.5f);
        }

        eco.next_syn -= n;
        if (eco.next_syn <= 0) {
            eco.syn_boost = 0.55f + 0.45f * (0.5f + 0.5f * fast_noise());
            synsect.burst_env = 1.0f;
            float gap = P.beat_samples * (1.2f - 0.85f * P.eco_density);
            eco.next_syn = (int32_t)clampf(gap * (0.5f + (0.5f + 0.5f * fast_noise())), SR * 0.12f, SR * 3.0f);
        }

        eco.next_wind -= n;
        if (eco.next_wind <= 0) {
            eco.wind_note = (float)key_notes[fast_u32() % KEYS];
            eco.wind_swell = 0.65f + 0.35f * (0.5f + 0.5f * fast_noise());
            eco.next_wind = (int32_t)(P.beat_samples * (2.0f + 3.0f * (0.5f + 0.5f * fast_noise())));
        }
        eco.syn_boost *= 0.988f;
        eco.wind_swell += (0.45f - eco.wind_swell) * 0.006f;
    } else {
        eco.syn_boost *= 0.94f;
        eco.wind_swell *= 0.94f;
    }

    /* Handle one-shot call release */
    if (V.call_mode && V.gate) {
        V.call_hold -= n;
        if (V.call_hold <= 0) {
            V.gate = 0;
            V.call_mode = 0;
            if (!P.drone_mode) {
                jt_env_gate(&V.amp_env, false);
                jt_env_gate(&V.artic_env, false);
            }
        }
    }

    /* 2. Block-rate pitch glide, articulation LFO / S&H, and filter tuning */
    V.cur_note += (V.target_note - V.cur_note) * P.glide_coeff;
    float a_env = jt_env_next(&V.artic_env);

    artic.lfo_ph = wrap01(artic.lfo_ph + P.artic_rate_hz / BLOCK_SR);
    float lfo_s = jt_sin(artic.lfo_ph);
    artic.sh_ph += (P.artic_rate_hz * 0.65f) / BLOCK_SR;
    if (artic.sh_ph >= 1.0f) {
        artic.sh_ph -= 1.0f;
        artic.sh_val = fast_noise();
        for (int j = 0; j < 5; j++) artic.sh_k[j] = fast_noise();
    }
    artic.sh_smooth += (artic.sh_val - artic.sh_smooth) * 0.14f;
    float mod_sig = P.artic_on ? (0.55f * lfo_s + 0.45f * artic.sh_smooth) * P.artic_depth : 0.0f;
    lfo_vis = P.artic_on ? (0.6f * lfo_s + 0.4f * artic.sh_smooth) : 0.0f;

    /* Morph species parameters */
    float eff_morph = P.morph + (V.call_mode ? V.morph_off : 0.0f);
    int sp0, sp1;
    float spf;
    morph_indices(eff_morph, &sp0, &sp1, &spf);
    const fauna_spec_t *s0 = &FAUNA_SPECS[sp0];
    const fauna_spec_t *s1 = &FAUNA_SPECS[sp1];

    float len_mul   = s0->len_mul   + (s1->len_mul   - s0->len_mul)   * spf;
    float pitch_off = s0->pitch_off + (s1->pitch_off - s0->pitch_off) * spf;
    float pitch_env = s0->pitch_env + (s1->pitch_env - s0->pitch_env) * spf;
    float syll_hz   = s0->syll_hz   + (s1->syll_hz   - s0->syll_hz)   * spf;
    float grit_bias = s0->grit_bias + (s1->grit_bias - s0->grit_bias) * spf;

    /* Fast creature syllable oscillation inside FAUNA */
    fauna.syll_ph = wrap01(fauna.syll_ph + (syll_hz * (0.7f + 0.7f * P.artic_rate_hz * 0.05f)) / BLOCK_SR);
    float syll_osc = jt_sin(fauna.syll_ph) * (0.25f + 0.75f * a_env);

    /* Compute 5 live Kelly-Lochbaum reflection coefficients strictly clamped to [-0.95, +0.95] */
    float k_cur[5];
    for (int j = 0; j < 5; j++) {
        float kb = s0->k_base[j] + (s1->k_base[j] - s0->k_base[j]) * spf;
        float kp = s0->k_peak[j] + (s1->k_peak[j] - s0->k_peak[j]) * spf;
        float kv = kb + (kp - kb) * clampf(a_env + 0.30f * syll_osc, 0.0f, 1.0f);
        if (P.artic_on) {
            float m_j = (0.55f * artic.sh_k[j] + 0.45f * lfo_s * ((j & 1) ? -1.0f : 1.0f));
            kv += m_j * 0.55f * P.artic_depth;
        }
        /* Throat size gently warps oral aperture */
        kv += (P.throat_size - 0.5f) * ((j >= 3) ? -0.35f : 0.22f);
        k_cur[j] = clampf(kv, -0.95f, 0.95f);
        k_live[j] = k_cur[j];
    }

    /* FAUNA segment delay length (1.1 .. 10.5 samples per segment -> 6.6..63 samples round-trip) */
    float size_scale = 0.42f + 1.55f * P.throat_size;
    float seg_delay = clampf(3.4f * len_mul * size_scale, 1.15f, 10.5f);

    /* FAUNA glottal pitch & mass-spring constants */
    float fauna_note = V.cur_note + pitch_off * 0.45f + (pitch_env + V.pitch_kick) * a_env
                       + mod_sig * 5.0f + syll_osc * 1.4f;
    float fauna_hz = clampf(jt_note_hz(fauna_note), 42.0f, 2600.0f);
    float fauna_inc = fauna_hz / SR;
    float eff_grit = clampf(0.55f * P.grit + 0.45f * grit_bias, 0.05f, 0.98f);
    float ms_w = clampf(6.2831853f * fauna_hz / SR, 0.015f, 0.52f);
    float ms_stiff = ms_w * ms_w * (1.0f + 0.55f * eff_grit);
    float ms_damp = ms_w * (0.28f - 0.14f * eff_grit);

    /* Which engines are active this block? */
    int eng = P.engine;
    bool run_fauna   = (eng == ENG_FAUNA   || eng == ENG_SWARM);
    bool run_synsect = (eng == ENG_SYNSECT || eng == ENG_SWARM);
    bool run_chimera = (eng == ENG_CHIMERA || eng == ENG_SWARM);

    /* SYNSECT block-rate chitin resonator tuning & chirp burst LFO */
    float syn_inc1 = 0.0f, syn_inc2 = 0.0f, syn_amp_mod = 0.0f;
    if (run_synsect) {
        float bm = SYN_BASE_MUL[sp0] + (SYN_BASE_MUL[sp1] - SYN_BASE_MUL[sp0]) * spf;
        float shz = SYN_STRID_HZ[sp0] + (SYN_STRID_HZ[sp1] - SYN_STRID_HZ[sp0]) * spf;
        float base_f = jt_note_hz(V.cur_note + mod_sig * 3.0f) * bm * (1.65f - 1.10f * P.throat_size);
        base_f = clampf(base_f, 260.0f, 4800.0f);

        float q_damp = 0.14f - 0.095f * clampf(0.35f + 0.65f * P.grit, 0.0f, 1.0f);
        for (int c = 0; c < 4; c++) {
            float r = SYN_RATIOS[sp0][c] + (SYN_RATIOS[sp1][c] - SYN_RATIOS[sp0][c]) * spf;
            float cf = clampf(base_f * r, 220.0f, 11800.0f);
            svf_set_k(&synsect.chitin[c], cf, q_damp, SR);
        }

        /* Double-LFO chirp bursts (phrase LFO * fast syllable pulse) */
        float burst_rate = 0.8f + 5.5f * P.artic_rate_hz * 0.08f + (eco_on ? 1.2f * P.eco_density : 0.0f);
        synsect.burst_ph = wrap01(synsect.burst_ph + burst_rate / BLOCK_SR);
        synsect.sub_ph   = wrap01(synsect.sub_ph + (burst_rate * 2.73f) / BLOCK_SR);
        float b1 = jt_sin(synsect.burst_ph);
        float b2 = jt_sin(synsect.sub_ph);
        float pulse = (b1 > -0.15f) ? (b1 + 0.15f) * 0.87f : 0.0f;
        float chirp = pulse * (0.45f + 0.55f * (b2 > 0.0f ? b2 : 0.0f));
        synsect.burst_env += (chirp - synsect.burst_env) * 0.22f;
        syn_amp_mod = clampf(synsect.burst_env + eco.syn_boost * 0.65f + a_env * 0.45f, 0.12f, 1.0f);

        float strid = shz * (0.55f + 1.25f * (1.0f - P.throat_size)) * (0.7f + 0.6f * syn_amp_mod);
        strid = clampf(strid * (1.0f + 0.35f * mod_sig), 14.0f, 340.0f);
        syn_inc1 = strid / SR;
        syn_inc2 = (strid * (1.13f + 0.24f * P.grit)) / SR;
    }
    syn_burst_vis = run_synsect ? syn_amp_mod : 0.0f;

    /* CHIMERA block-rate triple pitch-tracked ultra-resonant bandpass tuning */
    float chim_g[3] = {0.0f, 0.0f, 0.0f};
    if (run_chimera) {
        chimera.lfo1_ph = wrap01(chimera.lfo1_ph + (0.18f + 0.65f * P.artic_rate_hz * 0.06f) / BLOCK_SR);
        chimera.lfo2_ph = wrap01(chimera.lfo2_ph + (0.29f + 0.48f * P.artic_rate_hz * 0.06f) / BLOCK_SR);
        float c_lfo1 = jt_sin(chimera.lfo1_ph);
        float c_lfo2 = jt_sin(chimera.lfo2_ph);

        float c_note = (eng == ENG_SWARM && eco_on && !V.gate && eco.wind_note > 20.0f)
                       ? eco.wind_note : V.cur_note;
        float root_hz = jt_note_hz(c_note + mod_sig * 1.6f) * (0.65f + 1.15f * (1.0f - P.throat_size));
        root_hz = clampf(root_hz, 85.0f, 3200.0f);

        /* Ultra-resonant k_damp: lower k = tighter ghostly singing pitch */
        float k_chim = clampf(0.024f + 0.055f * P.grit, 0.024f, 0.085f);
        for (int b = 0; b < 3; b++) {
            float ratio = CHIM_RATIOS[sp0][b] + (CHIM_RATIOS[sp1][b] - CHIM_RATIOS[sp0][b]) * spf;
            float det = (b == 0) ? (1.0f + 0.008f * c_lfo1) :
                        (b == 1) ? (1.0f - 0.011f * c_lfo2) :
                                   (1.0f + 0.013f * (c_lfo1 * c_lfo2));
            float fh = clampf(root_hz * ratio * det, 70.0f, 9500.0f);
            svf_set_k(&chimera.bp[b], fh, k_chim, SR);
            float pan_mod = (b == 0) ? (0.78f + 0.22f * c_lfo1) :
                            (b == 1) ? (0.72f + 0.28f * c_lfo2) :
                                       (0.65f + 0.35f * (-c_lfo1));
            /* Compensate Simper SVF bandpass noise RMS scaling with sqrt(k) */
            chim_g[b] = pan_mod * jt_sqrt(k_chim) * 0.92f;
            chim_vis[b] = clampf(pan_mod * (0.25f + 0.75f * (V.amp_env.level + eco.wind_swell)), 0.0f, 1.0f);
        }
    } else {
        chim_vis[0] = chim_vis[1] = chim_vis[2] = 0.0f;
    }

    /* Bode shifter block constants */
    float bode_inc = absf(P.bode_hz) / SR;
    float bode_sign = (P.bode_hz >= 0.0f) ? -1.0f : 1.0f;
    float bode_target = P.bode_on ? 1.0f : 0.0f;

    float block_peak = 0.0f;
    float block_glot = 0.0f;

    /* 3. Per-sample DSP loop */
    for (int i = 0; i < n; i++) {
        samples++;

        float amp = jt_env_next(&V.amp_env);
        if (P.drone_mode) {
            float floor_e = 0.72f;
            if (amp < floor_e) amp = floor_e;
        }
        float v_env = amp * (0.55f + 0.45f * V.vel);
        float nz = fast_noise();

        /* ---- FAUNA: 5-segment Kelly-Lochbaum vocal tract + mass-spring glottis ---- */
        float y_fauna = 0.0f;
        if (run_fauna && v_env > 0.0005f) {
            fauna.glot_ph += fauna_inc;
            if (fauna.glot_ph >= 1.0f) fauna.glot_ph -= 1.0f;
            float gp = fauna.glot_ph;

            /* Rosenberg-style asymmetric glottal pulse (open phase 0..0.58) */
            float pulse;
            if (gp < 0.42f) {
                float u = gp * (1.0f / 0.42f);
                pulse = u * u * (3.0f - 2.0f * u);
            } else if (gp < 0.58f) {
                float u = (gp - 0.42f) * (1.0f / 0.16f);
                pulse = 1.0f - u * u;
            } else {
                pulse = 0.0f;
            }
            pulse = pulse * 1.85f - 0.52f;

            /* Coupled nonlinear mass-spring glottal membrane */
            float drive = pulse + 0.28f * fauna.throat_fb;
            float force = (drive - fauna.ms_x) * ms_stiff
                          - fauna.ms_v * ms_damp
                          - 0.22f * eff_grit * ms_stiff * fauna.ms_x * fauna.ms_x * fauna.ms_x;
            fauna.ms_v = clampf(fauna.ms_v + force, -1.4f, 1.4f);
            fauna.ms_x = clampf(fauna.ms_x + fauna.ms_v, -1.4f, 1.4f);

            /* Shaped breath turbulence */
            fauna.breath_lp += (nz - fauna.breath_lp) * (0.28f + 0.55f * eff_grit);
            float breath = nz - fauna.breath_lp;

            float exc = (pulse * (0.64f - 0.22f * eff_grit)
                         + fauna.ms_x * (0.36f + 0.44f * eff_grit)
                         + breath * (0.10f + 0.34f * eff_grit)) * v_env;

            /* Read traveling waves arriving at each segment end */
            uint8_t w = fauna.w;
            float f_in[KL_SEGS], b_in[KL_SEGS];
            for (int s = 0; s < KL_SEGS; s++) {
                f_in[s] = read_seg(fauna.fwd[s], w, seg_delay) * 0.986f;
                b_in[s] = read_seg(fauna.bwd[s], w, seg_delay) * 0.986f;
            }

            /* Glottal boundary (left end of segment 0) */
            float f_new[KL_SEGS], b_new[KL_SEGS];
            f_new[0] = jt_softclip(exc + 0.62f * b_in[0]);
            fauna.throat_fb = b_in[0];

            /* 5 Kelly-Lochbaum scattering junctions (strictly passive, |k| <= 0.95) */
            for (int j = 0; j < 5; j++) {
                float wj = k_cur[j] * (f_in[j] - b_in[j + 1]);
                f_new[j + 1] = jt_softclip(f_in[j] + wj);
                b_new[j]     = jt_softclip(b_in[j + 1] + wj);
            }

            /* Lip radiation boundary (right end of segment 5) */
            float lip_in = f_in[KL_SEGS - 1];
            fauna.lip_lp += (lip_in - fauna.lip_lp) * 0.42f;
            b_new[KL_SEGS - 1] = jt_softclip(-0.78f * fauna.lip_lp);

            /* Write updated waves into ring buffers */
            for (int s = 0; s < KL_SEGS; s++) {
                fauna.fwd[s][w] = f_new[s];
                fauna.bwd[s][w] = b_new[s];
            }
            fauna.w = (uint8_t)((w + 1u) & KL_MASK);

            /* Lip acoustic radiation (first-order highpass + DC blocker) */
            float raw_lip = lip_in - 0.72f * fauna.lip_lp;
            float y = raw_lip - fauna.dc_x + 0.992f * fauna.dc_y;
            fauna.dc_x = raw_lip;
            fauna.dc_y = y;
            y_fauna = y * 1.18f;

            float ae = absf(exc);
            if (ae > block_glot) block_glot = ae;
        } else if (run_fauna) {
            /* Gentle idle decay of glottal state */
            fauna.ms_x *= 0.995f;
            fauna.ms_v *= 0.995f;
            fauna.throat_fb *= 0.99f;
        }

        /* ---- SYNSECT: dual impulse-clocked alien insect swarm ---- */
        float y_syn = 0.0f;
        if (run_synsect) {
            float syn_gate = (eng == ENG_SWARM)
                             ? clampf(v_env * 0.75f + (eco_on ? (0.45f + 0.45f * eco.syn_boost) : 0.0f), 0.0f, 1.0f)
                             : clampf(v_env + (eco_on ? eco.syn_boost * 0.75f : 0.0f), 0.0f, 1.0f);
            if (syn_gate > 0.002f) {
                synsect.imp1_ph += syn_inc1;
                if (synsect.imp1_ph >= 1.0f) {
                    synsect.imp1_ph -= 1.0f;
                    synsect.click1 = 0.85f + 0.30f * absf(nz);
                }
                synsect.imp2_ph += syn_inc2;
                if (synsect.imp2_ph >= 1.0f) {
                    synsect.imp2_ph -= 1.0f;
                    synsect.click2 = -(0.72f + 0.30f * absf(nz));
                }
                float imp = (synsect.click1 + synsect.click2) * syn_amp_mod
                            + nz * (0.04f + 0.10f * P.grit) * syn_amp_mod;
                synsect.click1 *= 0.62f;
                synsect.click2 *= 0.62f;

                float body = 0.0f;
                for (int c = 0; c < 4; c++) {
                    jt_svf_next(&synsect.chitin[c], imp);
                    float b = synsect.chitin[c].band * (0.28f + 0.72f * synsect.chitin[c].k);
                    body += (c & 1) ? -b : b;
                }
                y_syn = body * 1.35f * syn_gate;
            }
        }

        /* ---- CHIMERA: zero-oscillator white-noise triple resonant bandpass ---- */
        float y_chim = 0.0f;
        if (run_chimera) {
            float chim_gate = (eng == ENG_SWARM)
                              ? clampf(v_env * 0.55f + (eco_on ? (0.40f + 0.38f * eco.wind_swell) : 0.0f), 0.0f, 1.0f)
                              : clampf(v_env + (eco_on ? eco.wind_swell * 0.65f : 0.0f), 0.0f, 1.0f);
            if (chim_gate > 0.002f) {
                /* Slightly pink-tilted white noise into 3 ultra-resonant bandpasses */
                chimera.lp_noise += (nz - chimera.lp_noise) * 0.55f;
                float c_in = (0.65f * nz + 0.35f * chimera.lp_noise);
                float c_sum = 0.0f;
                for (int b = 0; b < 3; b++) {
                    jt_svf_next(&chimera.bp[b], c_in);
                    c_sum += chimera.bp[b].band * chim_g[b];
                }
                y_chim = c_sum * 0.95f * chim_gate;
            }
        }

        /* Mix active engine(s) */
        float dry;
        switch (eng) {
        case ENG_FAUNA:   dry = y_fauna * 0.88f; break;
        case ENG_SYNSECT: dry = y_syn   * 0.86f; break;
        case ENG_CHIMERA: dry = y_chim  * 0.88f; break;
        default:          dry = y_fauna * 0.74f + y_syn * 0.48f + y_chim * 0.42f; break;
        }

        /* ---- Bode Hilbert Frequency Shifter ---- */
        bode.mix += (bode_target - bode.mix) * 0.004f;
        if (bode.mix > 0.001f) {
            float xa = dry;
            float xb = bode.b_delay;
            bode.b_delay = dry;
            for (int s = 0; s < 4; s++) {
                xa = run_ap2(&bode.a[s], HILB_A[s], xa);
                xb = run_ap2(&bode.b[s], HILB_B[s], xb);
            }
            bode.ph += bode_inc;
            if (bode.ph >= 1.0f) bode.ph -= 1.0f;
            float sv = jt_sin(bode.ph);
            float cp = bode.ph + 0.25f;
            if (cp >= 1.0f) cp -= 1.0f;
            float cv = jt_sin(cp);
            float shifted = xa * cv + bode_sign * xb * sv;
            dry = dry + (shifted - dry) * bode.mix;
        }

        /* ---- 16 kHz forest canopy reverb (every second sample) ---- */
        float y;
        if (alt ^= 1) {
            half_in = dry;
            y = dry + 0.5f * (wet_prev + wet_now) * P.rev_mix;
        } else {
            wet_prev = wet_now;
            wet_now = jt_reverb_next(&reverb, 0.5f * (half_in + dry));
            y = dry + wet_prev * P.rev_mix;
        }

        y = jt_softclip(y * 0.94f);
        float ay = absf(y);
        if (ay > block_peak) block_peak = ay;
        out[i] = (int16_t)(y * 29000.0f);
    }

    /* Block-rate visual envelope followers */
    if (block_peak > master_env) master_env += (block_peak - master_env) * 0.30f;
    else master_env *= 0.92f;

    if (block_glot > glot_env_vis) glot_env_vis += (block_glot - glot_env_vis) * 0.35f;
    else glot_env_vis *= 0.90f;
}

/* ---- visual particles for SYNSECT / SWARM insects ---- */
#define BUGS 10
static struct {
    float x, y, vx, vy, ph;
} bugs[BUGS];

static void init_bugs(void) {
    for (int i = 0; i < BUGS; i++) {
        bugs[i].x = 12.0f + (float)((i * 11) % 104);
        bugs[i].y = 11.0f + (float)((i * 7) % 18);
        bugs[i].vx = ((i & 1) ? 0.65f : -0.65f) * (0.6f + 0.1f * (float)(i & 3));
        bugs[i].vy = ((i & 2) ? 0.35f : -0.35f);
        bugs[i].ph = (float)i * 0.13f;
    }
}

static void step_bugs(float excite) {
    float spd = 0.7f + 2.4f * excite;
    for (int i = 0; i < BUGS; i++) {
        bugs[i].ph = wrap01(bugs[i].ph + 0.19f + 0.12f * excite);
        bugs[i].vx += fast_noise() * (0.14f + 0.35f * excite);
        bugs[i].vy += fast_noise() * (0.12f + 0.25f * excite);
        bugs[i].vx = clampf(bugs[i].vx, -1.8f, 1.8f);
        bugs[i].vy = clampf(bugs[i].vy, -1.1f, 1.1f);
        bugs[i].x += bugs[i].vx * spd;
        bugs[i].y += bugs[i].vy * spd;
        if (bugs[i].x < 4.0f)   { bugs[i].x = 4.0f;   bugs[i].vx = absf(bugs[i].vx); }
        if (bugs[i].x > 123.0f) { bugs[i].x = 123.0f; bugs[i].vx = -absf(bugs[i].vx); }
        if (bugs[i].y < 10.0f)  { bugs[i].y = 10.0f;  bugs[i].vy = absf(bugs[i].vy); }
        if (bugs[i].y > 30.0f)  { bugs[i].y = 30.0f;  bugs[i].vy = -absf(bugs[i].vy); }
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

/* 4x4 Bayer dither threshold (0..15) for organic shading */
static bool dither_px(int x, int y, int level16) {
    static const uint8_t B4[4][4] = {
        { 0,  8,  2, 10},
        {12,  4, 14,  6},
        { 3, 11,  1,  9},
        {15,  7, 13,  5},
    };
    return level16 > (int)B4[y & 3][x & 3];
}

/* Draw glowing pulsing alien eye / glottis on the left (center 9, 20) */
static void draw_alien_eye(int cx, int cy, float energy, float look) {
    float open = 3.2f + 4.4f * clampf(energy * 1.4f, 0.0f, 1.0f);
    for (int dx = -7; dx <= 7; dx++) {
        float u = (float)dx * (1.0f / 7.5f);
        float arch = (1.0f - u * u) * open;
        int y_top = cy - (int)(arch + 0.5f);
        int y_bot = cy + (int)(arch + 0.5f);
        jt_oled_pixel(cx + dx, y_top, true);
        jt_oled_pixel(cx + dx, y_bot, true);
        if (dx == -7 || dx == 7) jt_oled_pixel(cx + dx, cy, true);
    }
    /* Glowing alien slit pupil tracking articulation LFO */
    int px = cx + (int)(look * 2.2f);
    int ph = (int)(open * 0.65f);
    if (ph < 1) ph = 1;
    jt_oled_line(px, cy - ph, px, cy + ph, true);
    if (energy > 0.35f) {
        jt_oled_pixel(px - 1, cy, true);
        jt_oled_pixel(px + 1, cy, true);
    }
}

/* Draw flexing 5-segment alien vocal tract from live k_live[0..4] */
static void draw_fauna_tract(uint32_t ms, bool with_swarm_bugs) {
    const int cy = 20;
    float env = clampf(master_env * 1.35f, 0.0f, 1.0f);
    float glot = clampf(glot_env_vis * 1.3f, 0.0f, 1.0f);

    /* Alien eye / glottis on the left */
    draw_alien_eye(9, cy, glot > env ? glot : env, lfo_vis);

    /* Compute 6 tube radii from physical scattering areas A_{j+1} = A_j * (1-k)/(1+k) */
    float rad[KL_SEGS];
    float area = 1.0f, rmin = 1e9f, rmax = 0.0f;
    rad[0] = 1.0f;
    for (int j = 0; j < 5; j++) {
        float kj = clampf(k_live[j], -0.78f, 0.78f);
        area *= (1.0f - kj) / (1.0f + kj);
        area = clampf(area, 0.16f, 6.2f);
        rad[j + 1] = jt_sqrt(area);
    }
    for (int s = 0; s < KL_SEGS; s++) {
        if (rad[s] < rmin) rmin = rad[s];
        if (rad[s] > rmax) rmax = rad[s];
    }
    float span = rmax - rmin;
    if (span < 0.35f) span = 0.35f;
    float breathe = 0.75f + 0.35f * env;
    for (int s = 0; s < KL_SEGS; s++) {
        float norm = (rad[s] - rmin) / span;
        /* Map to 2.4..10.2 pixel half-height */
        rad[s] = (2.5f + 7.2f * norm) * breathe;
        if (rad[s] > 10.4f) rad[s] = 10.4f;
    }

    /* Draw organic curved upper & lower vocal tract walls across x = 19..114 (5 segments x 19 px) */
    const int x0 = 19;
    const int seg_w = 19;
    float anim = (float)(ms % 4000u) * 0.0025f;
    int prev_top = cy - (int)rad[0], prev_bot = cy + (int)rad[0];

    for (int seg = 0; seg < 5; seg++) {
        float r0 = rad[seg], r1 = rad[seg + 1];
        for (int dx = 0; dx < seg_w; dx++) {
            int x = x0 + seg * seg_w + dx;
            float u = (float)dx * (1.0f / (float)seg_w);
            /* Smoothstep curve for organic flesh walls */
            float sm = u * u * (3.0f - 2.0f * u);
            float r = r0 + (r1 - r0) * sm;
            /* Live vocal vibration ripple along wall */
            float rip = fast_sin(anim * 3.0f - (float)(x - x0) * 0.045f) * env * 1.4f;
            float rr = clampf(r + rip, 1.8f, 10.6f);

            int yt = cy - (int)(rr + 0.5f);
            int yb = cy + (int)(rr + 0.5f);
            if (yt < 9) yt = 9;
            if (yb > 31) yb = 31;

            /* Double-thick organic outer wall */
            jt_oled_pixel(x, yt, true);
            jt_oled_pixel(x, yb, true);
            if (x > x0) {
                jt_oled_line(x - 1, prev_top, x, yt, true);
                jt_oled_line(x - 1, prev_bot, x, yb, true);
            }
            prev_top = yt;
            prev_bot = yb;

            /* Tracheal rib rings at the 5 scattering junctions */
            if (dx == 0 && seg > 0) {
                for (int y = yt + 2; y <= yb - 2; y += 2)
                    jt_oled_pixel(x, y, true);
            } else if (env > 0.08f) {
                /* Dithered inner resonance glow + traveling acoustic core wave */
                int glow = (int)(env * 6.0f);
                if (glow > 0) {
                    if (dither_px(x, yt + 2, glow)) jt_oled_pixel(x, yt + 2, true);
                    if (dither_px(x, yb - 2, glow)) jt_oled_pixel(x, yb - 2, true);
                }
            }

            /* Traveling glottal pressure wave down the center of the throat */
            float wv = fast_sin((float)(x - x0) * 0.055f - anim * 5.0f) * env * (rr * 0.45f);
            int wy = cy + (int)(wv + (wv >= 0.0f ? 0.5f : -0.5f));
            if (wy > yt + 1 && wy < yb - 1) jt_oled_pixel(x, wy, true);
        }
    }

    /* Flared alien mouth opening + sound emission arcs at x = 114..127 */
    int mx = x0 + 5 * seg_w;
    int m_rad = (int)(rad[5] + 0.5f);
    if (m_rad > 10) m_rad = 10;
    jt_oled_line(mx, cy - m_rad, mx + 3, cy - m_rad - 1, true);
    jt_oled_line(mx, cy + m_rad, mx + 3, cy + m_rad + 1, true);

    if (env > 0.08f) {
        int arcs = env > 0.50f ? 3 : (env > 0.24f ? 2 : 1);
        int phase_px = (int)((ms / 55u) % 3u);
        for (int a = 0; a < arcs; a++) {
            int ax = mx + 4 + a * 3 + (phase_px >> 1);
            int ah = 3 + a * 2;
            if (ax < 127) {
                jt_oled_pixel(ax - 1, cy - ah, true);
                jt_oled_line(ax, cy - ah + 1, ax, cy + ah - 1, true);
                jt_oled_pixel(ax - 1, cy + ah, true);
            }
        }
    }

    /* In SWARM mode: overlay tiny darting insect pixel specks */
    if (with_swarm_bugs) {
        float se = syn_burst_vis;
        step_bugs(se * 0.8f + env * 0.4f);
        for (int i = 0; i < 8; i++) {
            int bx = (int)bugs[i].x;
            int by = (int)bugs[i].y;
            jt_oled_pixel(bx, by, true);
            if (bugs[i].ph < 0.5f) {
                jt_oled_pixel(bx - 1, by - 1, true);
                jt_oled_pixel(bx + 1, by - 1, true);
            } else {
                jt_oled_pixel(bx - 1, by, true);
                jt_oled_pixel(bx + 1, by, true);
            }
        }
    }
}

/* Draw SYNSECT swarming alien insects & stridulation wing ripples */
static void draw_synsect_swarm(uint32_t ms) {
    float se = clampf(syn_burst_vis * 0.7f + master_env * 0.8f, 0.0f, 1.0f);
    step_bugs(se);

    /* Expanding stridulation acoustic ripples around the first 3 insects */
    if (se > 0.12f) {
        int rad = 3 + (int)((ms / 28u) % 9u);
        for (int i = 0; i < 3; i++) {
            int cx = (int)bugs[i].x;
            int cy = (int)bugs[i].y;
            int r = (rad + i * 3) % 10 + 3;
            for (int a = 0; a < 12; a++) {
                float ph = (float)a * (1.0f / 12.0f);
                int px = cx + (int)(fast_sin(ph + 0.25f) * (float)r * 1.4f);
                int py = cy + (int)(fast_sin(ph) * (float)r * 0.75f);
                if (py >= 9 && py <= 31 && px >= 0 && px <= 127)
                    jt_oled_pixel(px, py, true);
            }
        }
    }

    /* Draw 10 alien insect silhouettes with flapping wings */
    for (int i = 0; i < BUGS; i++) {
        int bx = (int)bugs[i].x;
        int by = (int)bugs[i].y;
        /* Body */
        jt_oled_pixel(bx, by, true);
        jt_oled_pixel(bx + (bugs[i].vx >= 0.0f ? 1 : -1), by, true);
        /* Flapping wings */
        if (bugs[i].ph < 0.5f) {
            jt_oled_pixel(bx - 1, by - 1, true);
            jt_oled_pixel(bx + 1, by - 1, true);
            jt_oled_pixel(bx - 2, by - 2, true);
            jt_oled_pixel(bx + 2, by - 2, true);
        } else {
            jt_oled_pixel(bx - 1, by + 1, true);
            jt_oled_pixel(bx + 1, by + 1, true);
        }
    }
}

/* Draw CHIMERA swirling ghostly wind ribbons & triple-peak spectral mist */
static void draw_chimera_mist(uint32_t ms) {
    float env = clampf(master_env * 1.4f, 0.12f, 1.0f);
    float t = (float)(ms % 8000u) * 0.00125f;

    /* 3 glowing dithered spectral peak pillars for the 3 resonant bandpass filters */
    int sp0, sp1;
    float spf;
    morph_indices(cfg.morph, &sp0, &sp1, &spf);
    for (int b = 0; b < 3; b++) {
        float ratio = CHIM_RATIOS[sp0][b] + (CHIM_RATIOS[sp1][b] - CHIM_RATIOS[sp0][b]) * spf;
        int px = 18 + (int)((ratio - 0.9f) * 62.0f);
        if (px < 12) px = 12;
        if (px > 116) px = 116;
        int h = 4 + (int)(chim_vis[b] * 16.0f);
        for (int dx = -6; dx <= 6; dx++) {
            int col_h = h - absf((float)dx) * 2;
            if (col_h <= 0) continue;
            int dens = 10 - (dx < 0 ? -dx : dx);
            for (int dy = 0; dy < col_h; dy++) {
                int y = 31 - dy;
                if (y >= 9 && dither_px(px + dx, y, dens))
                    jt_oled_pixel(px + dx, y, true);
            }
        }
    }

    /* 3 swirling ghostly wind ribbons across x = 0..127 */
    for (int b = 0; b < 3; b++) {
        int base_y = 14 + b * 6;
        float freq = 0.018f + 0.009f * (float)b;
        float amp = (2.2f + 3.2f * chim_vis[b]) * env;
        float speed = t * (1.2f + 0.65f * (float)b);
        for (int x = 0; x < 128; x++) {
            float w = fast_sin((float)x * freq - speed + (float)b * 0.31f);
            int y = base_y + (int)(w * amp);
            if (y >= 9 && y <= 31) {
                jt_oled_pixel(x, y, true);
                if (((x + (int)(ms >> 5) + b * 7) & 7) == 0 && y + 1 <= 31)
                    jt_oled_pixel(x, y + 1, true);
            }
        }
    }
}

static void draw_play(uint32_t ms, const char *toast) {
    /* Top status bar (y = 0..7) */
    if (toast) {
        jt_oled_text(0, 0, toast);
    } else {
        jt_oled_text(0, 0, ENG_NAME[cfg.engine]);
        int sp = ((int)(cfg.morph + 0.5f)) % SPECIES;
        const char *sub = (cfg.engine == ENG_SYNSECT) ? SYN_NAME[sp] :
                          (cfg.engine == ENG_CHIMERA) ? CHIM_NAME[sp] : SP_NAME[sp];
        jt_oled_text(52, 0, sub);

        /* Compact status badges on right */
        if (cfg.bode_on) jt_oled_text(98, 0, "B");
        if (eco_on) {
            if (((ms / 240u) & 1u) == 0) jt_oled_text(108, 0, "E");
            else jt_oled_pixel(111, 3, true);
        }
        if (cfg.drone_mode) jt_oled_text(118, 0, "D");
    }

    /* Subtle horizon hairline */
    for (int x = 0; x < 128; x += 2) jt_oled_pixel(x, 8, true);

    /* Engine-specific living OLED canvas (y = 9..31) */
    if (cfg.engine == ENG_SYNSECT) {
        draw_synsect_swarm(ms);
    } else if (cfg.engine == ENG_CHIMERA) {
        draw_chimera_mist(ms);
    } else {
        draw_fauna_tract(ms, cfg.engine == ENG_SWARM);
    }
}

static void draw_modifier(int mod, const int owns[2], int save_pct) {
    char line[20], *p, *end = line + sizeof line - 1;

    if (save_pct >= 0) {
        jt_oled_text(0, 0, "SAVE TO EEPROM");
        draw_bar(0, 13, 128, 10, (float)save_pct * 0.01f, true);
        jt_oled_text(0, 24, "HOLD TO CONFIRM");
        return;
    }

    int sp = ((int)(cfg.morph + 0.5f)) % SPECIES;
    switch (mod) {
    case BTN_OSC:
        p = append_str(line, ENG_NAME[cfg.engine], end);
        p = append_str(p, " ", end);
        append_str(p, SP_NAME[sp], end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 10, "THROT");
        draw_bar(48, 10, 80, 7, cfg.throat_size, owns[0] != 0);
        jt_oled_text(0, 20, "GRIT");
        draw_bar(48, 20, 80, 7, cfg.grit, owns[1] != 0);
        break;
    case BTN_LFO:
        p = append_str(line, "ARTIC GLIDE ", end);
        append_int(p, (int)(cfg.glide * 100.0f + 0.5f), end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 10, "RATE");
        draw_bar(48, 10, 80, 7, cfg.artic_rate, owns[0] != 0);
        jt_oled_text(0, 20, "DEPTH");
        draw_bar(48, 20, 80, 7, cfg.artic_depth, owns[1] != 0);
        break;
    case BTN_FILTER: {
        int hz = (int)(bode_shift_hz(cfg.bode_shift) + (cfg.bode_shift >= 0.5f ? 0.5f : -0.5f));
        p = append_str(line, "BODE ", end);
        if (hz > 0) p = append_str(p, "+", end);
        p = append_int(p, hz, end);
        p = append_str(p, " SZ ", end);
        append_int(p, (int)(cfg.rev_size * 100.0f + 0.5f), end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 10, "SHIFT");
        draw_bar(48, 10, 80, 7, cfg.bode_shift, owns[0] != 0);
        jt_oled_text(0, 20, "REVRB");
        draw_bar(48, 20, 80, 7, cfg.rev_mix, owns[1] != 0);
        break;
    }
    case BTN_AMP:
        p = append_str(line, cfg.drone_mode ? "DRONE  OCT " : "CALL   OCT ", end);
        if (cfg.octave > 0) p = append_str(p, "+", end);
        append_int(p, cfg.octave, end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 10, "SWELL");
        draw_bar(48, 10, 80, 7, cfg.attack, owns[0] != 0);
        jt_oled_text(0, 20, "REL");
        draw_bar(48, 20, 80, 7, cfg.release, owns[1] != 0);
        break;
    case BTN_ARP:
        p = append_str(line, "ECOSYS BPM ", end);
        append_int(p, cfg.bpm, end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 10, "DENS");
        draw_bar(48, 10, 80, 7, cfg.eco_density, owns[0] != 0);
        jt_oled_text(0, 20, "CHAOS");
        draw_bar(48, 20, 80, 7, cfg.eco_chaos, owns[1] != 0);
        break;
    default:
        p = append_str(line, "SCALE ", end);
        append_str(p, SCALE_NAME[cfg.scale], end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 12, "KEYS 1-4: SCALE");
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

/* Per-key debouncer: 2 consecutive hits to press, 3 empty reads to release */
static uint16_t debounce_keys(uint16_t raw) {
    static uint16_t stable;
    static uint8_t cnt[KEYS];
    for (int k = 0; k < KEYS; k++) {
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
    float filter_knob[2] = {0.88f, 0.22f};  /* open & slightly resonant until moved */
    int last_mod = -1, active_btn = -1;
    uint32_t btn_down_ms = 0, sel_down_ms = 0;
    bool btn_acted = false, sel_down = false;
    bool saving = false;
    uint32_t save_since = 0;
    uint32_t draw_div = 0;
    uint32_t toast_until = 0;
    static char toast_buf[18];
    int active_midi_note = -1;
    bool seeded = false;

    jt_init();
    jt_store_load(STORE_AT, STORE_TAG, &cfg, sizeof cfg);
    if (cfg.engine >= ENGINES) cfg.engine = ENG_FAUNA;
    if (cfg.scale >= SCALES) cfg.scale = SC_HIJAZ;
    if (cfg.octave < -1 || cfg.octave > 1) cfg.octave = 0;
    if (cfg.bpm < 50 || cfg.bpm > 180) cfg.bpm = 112;
    if (cfg.morph < 0.0f || cfg.morph >= (float)SPECIES) cfg.morph = 4.0f;

    init_bugs();
    V.target_note = V.cur_note = 55.0f;
    V.vel = 0.82f;
    eco.wind_note = 55.0f;
    sync_params();
    rebuild_scale();

    jt_filter((uint16_t)(filter_knob[0] * 1000.0f), (uint16_t)(filter_knob[1] * 1000.0f));
    jt_audio_init(render);
    jt_usb_init();

    /* Settle inputs at startup so bogus first readings are ignored */
    for (int i = 0; i < 6; i++) { btn_held = read_buttons(); jt_delay_ms(8); }
    enc_last = jt_encoder();
    anchor[0] = jt_pot(JT_ADC_CUTOFF);
    anchor[1] = jt_pot(JT_ADC_RESONANCE);

    for (;;) {
        jt_delay_ms(8);
        uint32_t ms = samples / 32u;

        /* Incoming MIDI (USB or JT-4000M DIN socket) */
        while (jt_midi_get(ev)) {
            int kind = ev[0] & 0x0F;
            uint8_t d1 = ev[2], d2 = ev[3];
            if (kind == 9 && d2 > 0) {
                active_midi_note = d1;
                jt_irq_off();
                trigger_note((float)d1, (float)d2 * (1.0f / 127.0f), false, 0, 0.0f, 0.0f);
                jt_irq_on();
            } else if (kind == 8 || (kind == 9 && d2 == 0)) {
                if ((int)d1 == active_midi_note) {
                    active_midi_note = -1;
                    if (!touched && !cfg.drone_mode) {
                        jt_irq_off();
                        V.gate = 0;
                        jt_env_gate(&V.amp_env, false);
                        jt_env_gate(&V.artic_env, false);
                        jt_irq_on();
                    }
                }
            } else if (kind == 0xB) {
                if (d1 == 74) filter_knob[0] = (float)d2 * (1.0f / 127.0f);
                else if (d1 == 71) filter_knob[1] = (float)d2 * (1.0f / 127.0f);
                else if (d1 == 1) { cfg.artic_depth = (float)d2 * (1.0f / 127.0f); sync_params(); }
                else if (d1 == 123) {
                    active_midi_note = -1;
                    jt_irq_off();
                    V.gate = 0;
                    V.call_mode = 0;
                    jt_env_gate(&V.amp_env, false);
                    jt_env_gate(&V.artic_env, false);
                    jt_irq_on();
                }
            }
        }

        /* Poll controls every 8 ms */
        {
            bool force_draw = false;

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
                if (!rng_state) rng_state = 0x5A5AA5A5u;
                seeded = true;
            }

            /* Panel button tap vs hold */
            if (!escape) {
                for (int b = 0; b < BTNS; b++) {
                    if (pressed & (1u << b)) {
                        active_btn = b;
                        btn_down_ms = ms;
                        btn_acted = false;
                        force_draw = true;
                    }
                    if ((released & (1u << b)) && active_btn == b) {
                        if (!btn_acted && ms - btn_down_ms < 400u) {
                            char *tp = toast_buf, *te = toast_buf + sizeof toast_buf - 1;
                            switch (b) {
                            case BTN_OSC:
                                cfg.engine = (uint8_t)((cfg.engine + 1) % ENGINES);
                                sync_params();
                                tp = append_str(tp, "ENG: ", te);
                                append_str(tp, ENG_NAME[cfg.engine], te);
                                break;
                            case BTN_LFO:
                                cfg.artic_on = !cfg.artic_on;
                                sync_params();
                                append_str(tp, cfg.artic_on ? "ARTIC: ON" : "ARTIC: OFF", te);
                                break;
                            case BTN_FILTER:
                                cfg.bode_on = !cfg.bode_on;
                                sync_params();
                                if (cfg.bode_on) {
                                    int hz = (int)(bode_shift_hz(cfg.bode_shift) + (cfg.bode_shift >= 0.5f ? 0.5f : -0.5f));
                                    tp = append_str(tp, "BODE ", te);
                                    if (hz > 0) tp = append_str(tp, "+", te);
                                    tp = append_int(tp, hz, te);
                                    append_str(tp, "HZ", te);
                                } else {
                                    append_str(tp, "BODE: OFF", te);
                                }
                                break;
                            case BTN_AMP:
                                cfg.drone_mode = !cfg.drone_mode;
                                sync_params();
                                if (!cfg.drone_mode && !touched && active_midi_note < 0) {
                                    jt_irq_off();
                                    V.gate = 0;
                                    jt_env_gate(&V.amp_env, false);
                                    jt_env_gate(&V.artic_env, false);
                                    jt_irq_on();
                                }
                                append_str(tp, cfg.drone_mode ? "MODE: DRONE" : "MODE: CALL ENV", te);
                                break;
                            case BTN_ARP:
                                eco_on = !eco_on;
                                if (eco_on) {
                                    jt_irq_off();
                                    eco.next_fauna = 0;
                                    eco.next_syn = 0;
                                    eco.next_wind = 0;
                                    jt_irq_on();
                                }
                                append_str(tp, eco_on ? "ECOSYSTEM: ON" : "ECOSYSTEM: OFF", te);
                                break;
                            case BTN_SETTINGS:
                                cfg.scale = (uint8_t)((cfg.scale + 1) % SCALES);
                                rebuild_scale();
                                tp = append_str(tp, "SCALE: ", te);
                                append_str(tp, SCALE_NAME[cfg.scale], te);
                                break;
                            }
                            toast_until = ms + 750u;
                        }
                        active_btn = -1;
                        saving = false;
                        force_draw = true;
                    }
                }
            } else {
                active_btn = -1;
                saving = false;
            }

            int mod = (active_btn >= 0 && (now & (1u << active_btn))) ? active_btn : -1;

            /* SELECT press: tap = random alien creature call; SETTINGS + hold SELECT = save */
            if (pressed & 64) {
                if (mod == BTN_SETTINGS) {
                    saving = true;
                    save_since = ms;
                    btn_acted = true;
                    force_draw = true;
                } else if (mod < 0) {
                    sel_down = true;
                    sel_down_ms = ms;
                }
            }
            if (released & 64) {
                if (sel_down && ms - sel_down_ms < 450u) {
                    jt_irq_off();
                    trigger_random_call(0.65f);
                    jt_irq_on();
                    append_str(toast_buf, "ALIEN CALL!", toast_buf + sizeof toast_buf - 1);
                    toast_until = ms + 500u;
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
                    force_draw = true;
                }
            }

            /* SELECT turn: 8 counts per click, keep remainder */
            int steps = (int)((jt_encoder() - enc_last) / 8);
            if (steps) {
                enc_last += steps * 8;
                force_draw = true;
                if (mod < 0) {
                    cfg.morph += 0.25f * (float)steps;
                    while (cfg.morph < 0.0f) cfg.morph += (float)SPECIES;
                    while (cfg.morph >= (float)SPECIES) cfg.morph -= (float)SPECIES;
                    sync_params();
                } else {
                    btn_acted = true;
                    switch (mod) {
                    case BTN_OSC:
                        cfg.engine = (uint8_t)(((int)cfg.engine + steps % ENGINES + ENGINES) % ENGINES);
                        sync_params();
                        break;
                    case BTN_LFO:
                        cfg.glide = clampf(cfg.glide + 0.05f * (float)steps, 0.0f, 1.0f);
                        sync_params();
                        break;
                    case BTN_FILTER:
                        cfg.rev_size = clampf(cfg.rev_size + 0.05f * (float)steps, 0.0f, 1.0f);
                        sync_params();
                        break;
                    case BTN_AMP: {
                        int oct = cfg.octave + steps;
                        cfg.octave = (int8_t)(oct < -1 ? -1 : oct > 1 ? 1 : oct);
                        rebuild_scale();
                        break;
                    }
                    case BTN_ARP: {
                        int bpm = (int)cfg.bpm + steps * 2;
                        cfg.bpm = (uint8_t)(bpm < 50 ? 50 : bpm > 180 ? 180 : bpm);
                        sync_params();
                        break;
                    }
                    case BTN_SETTINGS:
                        cfg.scale = (uint8_t)(((int)cfg.scale + steps % SCALES + SCALES) % SCALES);
                        rebuild_scale();
                        break;
                    }
                }
            }

            /* Knobs with takeover on page/modifier change */
            if (mod != last_mod) {
                last_mod = mod;
                anchor[0] = jt_pot(JT_ADC_CUTOFF);
                anchor[1] = jt_pot(JT_ADC_RESONANCE);
                owns[0] = owns[1] = 0;
                force_draw = true;
            }
            bool dirty = false;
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
                    dirty = true;
                    switch (mod) {
                    case BTN_OSC:    if (i == 0) cfg.throat_size = v; else cfg.grit = v; break;
                    case BTN_LFO:    if (i == 0) cfg.artic_rate = v;  else cfg.artic_depth = v; break;
                    case BTN_FILTER: if (i == 0) cfg.bode_shift = v;  else cfg.rev_mix = v; break;
                    case BTN_AMP:    if (i == 0) cfg.attack = v;      else cfg.release = v; break;
                    case BTN_ARP:    if (i == 0) cfg.eco_density = v; else cfg.eco_chaos = v; break;
                    default:         dirty = false; break;
                    }
                }
            }
            if (dirty) sync_params();

            /* Drive real analog filter directly (full 0..1000 resonance for self-oscillation) */
            jt_filter((uint16_t)(filter_knob[0] * 1000.0f), (uint16_t)(filter_knob[1] * 1000.0f));

            /* Touch keys */
            if (mod >= 0) {
                int k = jt_keyboard_lowest(down);
                if (k >= 0) {
                    btn_acted = true;
                    force_draw = true;
                    if (mod == BTN_OSC && k < SPECIES) {
                        cfg.morph = (float)k;
                        sync_params();
                    } else if (mod == BTN_SETTINGS && k < SCALES) {
                        cfg.scale = (uint8_t)k;
                        rebuild_scale();
                    }
                }
            } else {
                if (down) {
                    /* Trigger highest newly pressed key (or lowest if multiple) */
                    int k = jt_keyboard_lowest(down);
                    if (k >= 0) {
                        uint8_t mn = key_notes[k];
                        jt_irq_off();
                        trigger_note((float)mn, 0.88f, false, 0, 0.0f, 0.0f);
                        jt_irq_on();
                    }
                } else if (up && !stable && active_midi_note < 0) {
                    if (!cfg.drone_mode) {
                        jt_irq_off();
                        V.gate = 0;
                        jt_env_gate(&V.amp_env, false);
                        jt_env_gate(&V.artic_env, false);
                        jt_irq_on();
                    }
                } else if (up && stable) {
                    /* Legato return to still-held key */
                    int k = jt_keyboard_lowest(stable);
                    if (k >= 0) {
                        jt_irq_off();
                        V.target_note = (float)key_notes[k];
                        jt_irq_on();
                    }
                }
            }

            /* Button lights */
            uint8_t want = 0;
            if (mod >= 0) {
                want = (uint8_t)(1u << mod);
            } else {
                if (call_flash) { want |= JT_LED_OSC; call_flash = 0; }
                if (cfg.artic_on) want |= JT_LED_LFO;
                if (cfg.bode_on) want |= JT_LED_FILTER;
                if (cfg.drone_mode) want |= JT_LED_AMP;
                if (eco_on && !eco_pulse) want |= JT_LED_ARP;
                eco_pulse = 0;
                if (cfg.engine == ENG_SWARM) want |= JT_LED_SETTINGS;
            }
            if (want != leds) { leds = want; jt_leds(leds); }

            /* Refresh OLED at ~60 Hz (every 2nd 8 ms poll) or immediately on UI event */
            if (force_draw || ((++draw_div & 1u) == 0)) {
                jt_oled_clear();
                if (mod >= 0) {
                    int pct = saving ? (int)((ms - save_since) * 100u / SAVE_HOLD_MS) : -1;
                    draw_modifier(mod, owns, pct);
                } else {
                    const char *toast = (ms < toast_until) ? toast_buf : 0;
                    draw_play(ms, toast);
                }
                jt_oled_flush();
            }
        }
    }
}
