/* Spore: a Genetic Pocket Synplant for the JT-4000 Micro / JT-4000M.
 *
 * A living alien botanical synthesizer driven by a 16-float DNA genome (2-op FM with
 * sub-octave darkpsy bubbling, phase-distortion/wavefolder, clocked LFSR grit, bipolar
 * pitch envelope, saturating JP-8000 comb resonator, 16-stage allpass laser phase
 * disperser, morphing LP/BP/HP SVF, alien LFO/S&H, and 16 kHz reverb into the real
 * analog resonant lowpass filter).
 *
 * The 16 capacitive touch keys sprout 16 mutated branches around a central Seed DNA.
 * Turn SELECT to grow or retract the 16 tendrils in real time, hold OSC + touch a key
 * to plant that mutant as the next generation's seed, and tap AMP to switch between
 * GROW (16 mutant branches) and PLAY (perform your bred organism polyphonically).
 *
 *   touch keys         GROW: audition mutant branch 1..16 | PLAY: play bred seed (3-voice)
 *   SELECT turn        GROWTH RADIUS (0%..100%): grow/retract the 16 tendrils
 *   SELECT tap         audition the central unmutated Seed
 *   CUTOFF, RESONANCE  hardware analog filter (full self-oscillating resonance), once moved
 *
 *   OSC      tap: MUTATE (reroll the 16 branch directions, keep current seed)
 *            hold + touch key: PLANT that branch as the new seed (GEN++, pushes undo)
 *            hold + knobs: Seed FM Depth, Seed Pitch Sweep | SELECT: Seed FM Ratio
 *   LFO      tap: next starter spore (LASER, BUBBLE, ALIEN, GOA, SWARM, CRYSTAL, ACID, VOID)
 *            hold + key 1..8: pick starter spore | SELECT: cycle starter spore
 *            hold + knobs: Seed Comb/Disperser, Seed LFO Warble
 *   FILTER   tap: toggle Disperser/Reverb FX Boost
 *            hold + knobs: Reverb Mix, Reverb Size | SELECT: Scale (HIJAZ, MINOR, PENTA, CHROM)
 *   AMP      tap: toggle GROW (16 mutant branches) vs PLAY (playable keyboard)
 *            hold + knobs: Global Decay Scale, Looping Env | SELECT: Octave (-1..+1)
 *   ARP      tap: toggle Spore Arp (cycles mutated branches in GROW or notes in PLAY)
 *            hold + knobs: Arp Pattern, Gate Length | SELECT: BPM (70..165)
 *            hold + key 1..6: pick Arp Pattern directly
 *   SETTINGS tap: UNDO PLANT (4-level undo stack restores previous parent generation)
 *            hold SETTINGS + hold SELECT (1 s): save bred seed + generation to EEPROM
 *
 * MIDI (USB or JT-4000M DIN socket): Note On/Off plays the bred Seed DNA polyphonically
 * (3 voices). CC 74 controls cutoff, CC 71 resonance, CC 1 growth radius.
 */
#include "jt4000.h"
#include "jt_dsp.h"

#define SR ((float)JT_SAMPLE_RATE)
#define VOICES 3
#define BRANCHES 16
#define COMB_LEN 256
#define COMB_MASK (COMB_LEN - 1)
#define DISP_STAGES 16
#define UNDO_DEPTH 4
#define STORE_AT 0x0C00
#define STORE_TAG JT_TAG('S', 'P', 'O', 'R')
#define SAVE_HOLD_MS 1000u

enum { BTN_OSC, BTN_LFO, BTN_FILTER, BTN_AMP, BTN_ARP, BTN_SETTINGS, BTNS };

/* 16-float DNA genome indices (all normalized 0..1) */
enum {
    G_OSC_RATIO,    /* 0: FM mod ratio 0.15x..6.5x (sub-octave bubbling -> bell) */
    G_FM_DEPTH,     /* 1: static FM index */
    G_FM_ENV,       /* 2: enveloped FM burst */
    G_OSC_WAVE,     /* 3: continuous phase-distortion -> West-Coast wavefold */
    G_NOISE,        /* 4: pitch-tracked clocked LFSR / white alien grit */
    G_PITCH_ENV,    /* 5: bipolar pitch sweep (<0.5 down laser, >0.5 up swoop) */
    G_COMB_MIX,     /* 6: saturating JP-8000 comb resonator wet mix */
    G_COMB_FB,      /* 7: bipolar comb feedback (<0.5 hollow tube, >0.5 metallic) */
    G_DISP_AMT,     /* 8: 16-stage allpass laser phase disperser amount */
    G_DISP_FREQ,    /* 9: allpass disperser corner frequency */
    G_SVF_CUT,      /* 10: digital SVF cutoff (pre-analog filter) */
    G_SVF_RES,      /* 11: digital SVF resonance */
    G_SVF_MODE,     /* 12: continuous LP (0) -> BP (0.5) -> HP (1) morph */
    G_ENV_ATT,      /* 13: envelope attack time */
    G_ENV_DEC,      /* 14: envelope decay/release time */
    G_LFO_MOD,      /* 15: alien LFO rate, depth, and sine -> S&H morph */
    GENES
};

typedef struct {
    float g[GENES];
} dna_t;

enum {
    SEED_LASER, SEED_BUBBLE, SEED_ALIEN, SEED_GOA,
    SEED_SWARM, SEED_CRYSTAL, SEED_ACID, SEED_VOID,
    STARTERS
};

enum { SCALE_HIJAZ, SCALE_MINOR, SCALE_PENTA, SCALE_CHROM, SCALES };
enum { ARP_UP, ARP_DOWN, ARP_ZIGZAG, ARP_RAND, ARP_BLOOM, ARP_PULSE, ARP_PATS };

static const char *const STARTER_NAME[STARTERS] = {
    "LASER", "BUBBLE", "ALIEN", "GOA", "SWARM", "CRYSTAL", "ACID", "VOID"
};
static const char *const STARTER_SHORT[STARTERS] = {
    "LASR", "BUBL", "ALIN", "GOA ", "SWRM", "CRYS", "ACID", "VOID"
};
static const char *const SCALE_NAME[SCALES] = {"HIJAZ", "MINOR", "PENTA", "CHROM"};
static const char *const ARP_NAME[ARP_PATS] = {"UP", "DOWN", "ZIG", "RAND", "BLOM", "PULS"};
static const char *const NOTE_NAME[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

/* 8 curated starter spores: {ratio, fm_d, fm_e, wave, noise, p_env, comb_m, comb_f,
 *                            disp_a, disp_f, svf_c, svf_r, svf_m, att, dec, lfo} */
static const dna_t STARTER_DNA[STARTERS] = {
    /* LASER: downward psytrance zap + 16-stage allpass slinky chirp */
    {{0.43f, 0.20f, 0.74f, 0.34f, 0.08f, 0.10f, 0.22f, 0.78f,
      0.86f, 0.42f, 0.76f, 0.56f, 0.16f, 0.01f, 0.40f, 0.22f}},
    /* BUBBLE: darkpsy sub-octave FM bubbling into resonant bandpass */
    {{0.08f, 0.64f, 0.68f, 0.46f, 0.05f, 0.30f, 0.32f, 0.24f,
      0.58f, 0.30f, 0.48f, 0.78f, 0.48f, 0.03f, 0.46f, 0.76f}},
    /* ALIEN: upward sci-fi swoop + hollow negative comb + disperser */
    {{0.68f, 0.42f, 0.56f, 0.62f, 0.14f, 0.86f, 0.62f, 0.14f,
      0.78f, 0.54f, 0.62f, 0.64f, 0.34f, 0.07f, 0.56f, 0.52f}},
    /* GOA: classic 90s wavefolded saw-FM squelch lead */
    {{0.43f, 0.30f, 0.50f, 0.72f, 0.04f, 0.50f, 0.26f, 0.72f,
      0.34f, 0.58f, 0.68f, 0.62f, 0.08f, 0.01f, 0.50f, 0.26f}},
    /* SWARM: clocked LFSR insect hive + metallic positive comb */
    {{0.86f, 0.68f, 0.42f, 0.58f, 0.46f, 0.54f, 0.72f, 0.88f,
      0.46f, 0.72f, 0.64f, 0.58f, 0.42f, 0.04f, 0.48f, 0.86f}},
    /* CRYSTAL: glassy 2.76x bell overtone + shimmering comb */
    {{0.75f, 0.32f, 0.62f, 0.16f, 0.02f, 0.50f, 0.54f, 0.82f,
      0.40f, 0.76f, 0.86f, 0.34f, 0.10f, 0.01f, 0.74f, 0.14f}},
    /* ACID: mutated 303-from-Mars phase-distortion resonant lowpass */
    {{0.43f, 0.16f, 0.38f, 0.52f, 0.03f, 0.46f, 0.12f, 0.62f,
      0.22f, 0.36f, 0.44f, 0.82f, 0.04f, 0.01f, 0.38f, 0.18f}},
    /* VOID: deep alien pad/drone with sub-harmonic FM & lush tail */
    {{0.28f, 0.46f, 0.28f, 0.38f, 0.14f, 0.54f, 0.56f, 0.18f,
      0.64f, 0.28f, 0.56f, 0.46f, 0.22f, 0.38f, 0.88f, 0.34f}},
};

/* Musical scale intervals (semitones above D3 = 50, or C3 = 48) */
static const uint8_t HIJAZ_INT[7] = {0, 1, 4, 5, 7, 8, 10};      /* Phrygian dominant / Goa! */
static const uint8_t MINOR_INT[7] = {0, 2, 3, 5, 7, 8, 10};      /* Natural minor */
static const uint8_t PENTA_INT[5] = {0, 3, 5, 7, 10};            /* Minor pentatonic */

/* ---- helpers (no C stdlib) ---- */
static inline float clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }
static inline float absf(float x) { return x < 0.0f ? -x : x; }

/* jt_sin requires phase strictly in [0, 1). Wrap unconditionally before every call. */
static inline float wrap01(float p) {
    p -= (float)(int)p;
    if (p < 0.0f) p += 1.0f;
    if (p >= 1.0f) p -= 1.0f;
    return p;
}

static inline float cos01(float p) { return jt_sin(wrap01(p + 0.25f)); }

/* Explicit element-wise copies/clears to prevent GCC emitting memcpy/memset under -nostdlib. */
static void copy_dna(dna_t *dst, const dna_t *src) {
    volatile float *d = dst->g;
    for (int i = 0; i < GENES; i++) d[i] = src->g[i];
}

static void clear_floats(float *buf, int n) {
    volatile float *p = buf;
    for (int i = 0; i < n; i++) p[i] = 0.0f;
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

static uint32_t xorshift32(uint32_t *s) {
    uint32_t x = *s;
    if (!x) x = 0x9E3779B9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

static float prng_bipolar(uint32_t *s) {
    return (float)(int32_t)xorshift32(s) * (1.0f / 2147483648.0f);
}

/* ---- persistent saved organism & settings ---- */
typedef struct {
    dna_t seed;
    uint32_t mut_seed;
    uint16_t gen;
    uint8_t starter_idx;
    uint8_t play_mode;      /* 0 = GROW (16 branches), 1 = PLAY (bred seed keyboard) */
    uint8_t scale;
    uint8_t arp_pat;
    uint8_t fx_boost;
    int8_t octave;
    uint8_t bpm;
    uint8_t _pad[3];
    float growth;           /* 0..1 */
    float rev_mix;          /* 0..1 */
    float rev_size;         /* 0..1 */
    float decay_scale;      /* 0..1 (0.5 = 1.0x) */
    float loop_env;         /* 0..1 (West-Coast looping envelope amount) */
    float arp_gate;         /* 0..1 */
} state_t;

static state_t st = {
    .mut_seed = 0x51C0DE17u,
    .gen = 1,
    .starter_idx = SEED_LASER,
    .play_mode = 0,
    .scale = SCALE_HIJAZ,
    .arp_pat = ARP_UP,
    .fx_boost = 0,
    .octave = 0,
    .bpm = 128,
    .growth = 0.42f,
    .rev_mix = 0.34f,
    .rev_size = 0.58f,
    .decay_scale = 0.50f,
    .loop_env = 0.0f,
    .arp_gate = 0.55f,
};

/* 16 deterministic mutation vectors (-1..+1 per gene) around st.seed */
static dna_t mut[BRANCHES];
static float branch_mag[BRANCHES];  /* visual tendril length variation per branch */

/* 4-level undo stack for PLANT and starter switches */
typedef struct {
    dna_t seed;
    uint32_t mut_seed;
    uint16_t gen;
    uint8_t starter_idx;
    float growth;
} undo_entry_t;

static undo_entry_t undo_stack[UNDO_DEPTH];
static int undo_count = 0;

static void push_undo(void) {
    if (undo_count < UNDO_DEPTH) {
        int idx = undo_count++;
        copy_dna(&undo_stack[idx].seed, &st.seed);
        undo_stack[idx].mut_seed = st.mut_seed;
        undo_stack[idx].gen = st.gen;
        undo_stack[idx].starter_idx = st.starter_idx;
        undo_stack[idx].growth = st.growth;
    } else {
        for (int i = 0; i < UNDO_DEPTH - 1; i++) {
            copy_dna(&undo_stack[i].seed, &undo_stack[i + 1].seed);
            undo_stack[i].mut_seed = undo_stack[i + 1].mut_seed;
            undo_stack[i].gen = undo_stack[i + 1].gen;
            undo_stack[i].starter_idx = undo_stack[i + 1].starter_idx;
            undo_stack[i].growth = undo_stack[i + 1].growth;
        }
        int idx = UNDO_DEPTH - 1;
        copy_dna(&undo_stack[idx].seed, &st.seed);
        undo_stack[idx].mut_seed = st.mut_seed;
        undo_stack[idx].gen = st.gen;
        undo_stack[idx].starter_idx = st.starter_idx;
        undo_stack[idx].growth = st.growth;
    }
}

/* Generate 16 organically related yet diverse mutation vectors around the radial bulb. */
static void rebuild_mutations(void) {
    uint32_t s = st.mut_seed;
    float ph1[GENES], ph2[GENES];
    for (int g = 0; g < GENES; g++) {
        ph1[g] = 0.5f + 0.5f * prng_bipolar(&s);
        ph2[g] = 0.5f + 0.5f * prng_bipolar(&s);
    }
    for (int k = 0; k < BRANCHES; k++) {
        float ang = (float)k * (1.0f / (float)BRANCHES);
        float sum = 0.0f;
        for (int g = 0; g < GENES; g++) {
            float radial = 0.52f * jt_sin(wrap01(ang + ph1[g]))
                         + 0.24f * jt_sin(wrap01(2.0f * ang + ph2[g]));
            float leap = prng_bipolar(&s);
            /* Sparse strong mutations mixed with smooth radial gradient */
            float r = radial * 0.60f + leap * ((absf(leap) > 0.45f) ? 0.65f : 0.22f);
            r = clampf(r, -1.0f, 1.0f);
            mut[k].g[g] = r;
            sum += absf(r);
        }
        branch_mag[k] = clampf(sum * (1.0f / (float)GENES) * 1.45f, 0.25f, 1.0f);
    }
}

static void compute_branch_dna(dna_t *out, int k) {
    if (k < 0 || k >= BRANCHES) {
        copy_dna(out, &st.seed);
        return;
    }
    float gr = st.growth * 0.78f;
    for (int g = 0; g < GENES; g++) {
        out->g[g] = clampf(st.seed.g[g] + gr * mut[k].g[g], 0.0f, 1.0f);
    }
}

/* ---- scale mapping ---- */
static uint8_t scale_note(int k) {
    int base = 50 + st.octave * 12;     /* D3 root (classic Goa/Psy key) */
    int pitch;
    switch (st.scale) {
    case SCALE_HIJAZ:
        pitch = base + (k / 7) * 12 + HIJAZ_INT[k % 7];
        break;
    case SCALE_MINOR:
        pitch = base + (k / 7) * 12 + MINOR_INT[k % 7];
        break;
    case SCALE_PENTA:
        pitch = base + (k / 5) * 12 + PENTA_INT[k % 5];
        break;
    default: /* CHROM */
        pitch = 47 + k + st.octave * 12;
        break;
    }
    if (pitch < 33) pitch = 33;
    if (pitch > 92) pitch = 92;
    return (uint8_t)pitch;
}

/* ---- 3-voice polyphonic genetic voice engine ---- */
typedef struct {
    dna_t dna;
    float comb[COMB_LEN];
    float disp_z[DISP_STAGES];
    jt_svf_t svf;
    uint16_t comb_w;
    uint16_t lfsr;
    float lfsr_ph;
    float lfsr_out;
    float car_ph, mod_ph;
    float lfo_ph, lfo_held;
    float amp_env;
    float fm_env;
    float p_env;
    float comb_lp;
    float disp_fb;
    float dc_x, dc_y;
    float note;
    float vel;
    float energy;
    uint32_t age;
    int8_t branch_idx;      /* 0..15 for branch/key, -1 for central seed, -2 for MIDI */
    uint8_t midi_note;
    uint8_t env_stage;      /* 0 idle, 1 attack, 2 decay/sustain, 3 release */
    uint8_t active;
    uint8_t held;
    uint8_t is_arp;
} voice_t;

static voice_t voices[VOICES];
static jt_reverb_t reverb;

/* Shared volatile state between main loop and render() */
static volatile uint32_t samples;
static volatile float master_env;
static volatile float branch_energy[BRANCHES];
static volatile float branch_pulse[BRANCHES];   /* 0..1 traveling spore-orb position */
static volatile uint8_t arp_on;
static volatile int8_t arp_last_branch = -1;
static volatile uint8_t arp_beat_flash;
static volatile uint8_t voice_flash;
static volatile uint32_t audio_rng = 0x2468ACE1u;
static uint32_t voice_clock;

/* Block-rate synchronized parameters (written in main loop, read in render) */
static struct {
    float rev_mix;
    float decay_mul;
    float loop_env;
    float step_samples;
    float gate_samples;
    uint8_t fx_boost;
    uint8_t arp_pat;
    uint8_t play_mode;
} P;

static void sync_params(void) {
    float rmix = st.rev_mix * 0.72f + (st.fx_boost ? 0.18f : 0.0f);
    P.rev_mix = clampf(rmix, 0.0f, 0.88f);
    P.decay_mul = 0.30f + 2.20f * st.decay_scale * st.decay_scale; /* 0.30x .. 2.50x */
    P.loop_env = st.loop_env;
    P.fx_boost = st.fx_boost;
    P.arp_pat = st.arp_pat;
    P.play_mode = st.play_mode;
    P.step_samples = SR * 15.0f / (float)st.bpm;                   /* 16th note */
    P.gate_samples = P.step_samples * (0.18f + 0.77f * st.arp_gate);
    reverb.decay = clampf(0.28f + 0.62f * st.rev_size + (st.fx_boost ? 0.10f : 0.0f), 0.20f, 0.94f);
    reverb.damp = 0.32f;
}

static float audio_noise(void) {
    uint32_t x = audio_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    audio_rng = x;
    return (float)(int32_t)x * (1.0f / 2147483648.0f);
}

/* Trigger a voice. Call from render() or with interrupts off. */
static void trigger_voice(int branch_idx, uint8_t midi_note, float vel, const dna_t *dna, bool is_arp) {
    /* Reuse same branch/key voice if active, otherwise steal quietest/oldest */
    int best = -1;
    if (branch_idx >= 0) {
        for (int i = 0; i < VOICES; i++) {
            if (voices[i].active && voices[i].branch_idx == branch_idx && voices[i].is_arp == (uint8_t)is_arp) {
                best = i;
                break;
            }
        }
    }
    if (best < 0) {
        float best_score = 1e9f;
        for (int i = 0; i < VOICES; i++) {
            voice_t *v = &voices[i];
            float score;
            if (!v->active) score = -2.0f;
            else if (v->env_stage == 3) score = -1.0f + v->amp_env;
            else score = v->amp_env + (float)(v->age & 0xFFFFu) * 1e-6f;
            if (score < best_score) { best_score = score; best = i; }
        }
    }

    voice_t *v = &voices[best];
    copy_dna(&v->dna, dna);
    clear_floats(v->comb, COMB_LEN);
    clear_floats(v->disp_z, DISP_STAGES);
    v->svf.s1 = v->svf.s2 = 0.0f;
    v->comb_w = 0;
    v->comb_lp = 0.0f;
    v->disp_fb = 0.0f;
    v->dc_x = v->dc_y = 0.0f;
    v->car_ph = 0.0f;
    v->mod_ph = 0.0f;
    v->lfo_ph = 0.0f;
    v->lfo_held = audio_noise();
    v->lfsr = (uint16_t)(0x15Au ^ (uint16_t)(midi_note * 7u));
    if (!v->lfsr) v->lfsr = 0x15Au;
    v->lfsr_ph = 0.0f;
    v->lfsr_out = 1.0f;

    v->note = (float)midi_note;
    v->midi_note = midi_note;
    v->vel = clampf(vel, 0.25f, 1.0f);
    v->branch_idx = (int8_t)branch_idx;
    v->amp_env = 0.0f;
    v->fm_env = 1.0f;
    v->p_env = 1.0f;
    v->env_stage = 1;
    v->active = 1;
    v->held = 1;
    v->is_arp = is_arp ? 1 : 0;
    v->energy = 0.85f;
    v->age = ++voice_clock;

    if (branch_idx >= 0 && branch_idx < BRANCHES) {
        branch_energy[branch_idx] = 1.0f;
        branch_pulse[branch_idx] = 0.01f;
    }
    voice_flash = 1;
}

static void release_branch(int branch_idx) {
    jt_irq_off();
    for (int i = 0; i < VOICES; i++) {
        if (voices[i].active && !voices[i].is_arp && voices[i].branch_idx == branch_idx) {
            voices[i].held = 0;
            if (voices[i].env_stage != 0) voices[i].env_stage = 3;
        }
    }
    jt_irq_on();
}

static void release_midi_note(uint8_t note) {
    jt_irq_off();
    for (int i = 0; i < VOICES; i++) {
        if (voices[i].active && voices[i].branch_idx == -2 && voices[i].midi_note == note) {
            voices[i].held = 0;
            if (voices[i].env_stage != 0) voices[i].env_stage = 3;
        }
    }
    jt_irq_on();
}

/* ---- Spore Arp sequencer (sample-clocked inside render) ---- */
static struct {
    int32_t step_left;
    int32_t gate_left;
    uint8_t step;
    uint32_t rng;
} arp = { .rng = 0x7A3B91C5u };

static void arp_release_voices(void) {
    for (int i = 0; i < VOICES; i++) {
        if (voices[i].active && voices[i].is_arp) {
            voices[i].held = 0;
            if (voices[i].env_stage != 0) voices[i].env_stage = 3;
        }
    }
}

static void arp_trigger_step(void) {
    static const uint8_t ZIG_SEQ[16] = {0, 8, 2, 10, 4, 12, 6, 14, 1, 9, 3, 11, 5, 13, 7, 15};
    static const uint8_t BLOOM_SEQ[16] = {7, 8, 6, 9, 5, 10, 4, 11, 3, 12, 2, 13, 1, 14, 0, 15};
    static const uint8_t PULSE_SEQ[16] = {0, 0, 7, 0, 4, 0, 11, 3, 0, 0, 8, 2, 5, 12, 7, 14};

    int s = arp.step;
    arp.step = (uint8_t)((s + 1) & 15);
    if ((s & 3) == 0) arp_beat_flash = 1;

    int k;
    switch (P.arp_pat) {
    case ARP_UP:     k = s; break;
    case ARP_DOWN:   k = 15 - s; break;
    case ARP_ZIGZAG: k = ZIG_SEQ[s]; break;
    case ARP_RAND:   k = (int)(xorshift32(&arp.rng) & 15u); break;
    case ARP_BLOOM:  k = BLOOM_SEQ[s]; break;
    default:         k = PULSE_SEQ[s]; break;
    }

    dna_t d;
    if (P.play_mode) copy_dna(&d, &st.seed);
    else compute_branch_dna(&d, k);

    uint8_t note = scale_note(k);
    float vel = ((s & 3) == 0) ? 0.96f : 0.78f;
    trigger_voice(k, note, vel, &d, true);
    arp_last_branch = (int8_t)k;
    arp.gate_left = (int32_t)P.gate_samples;
    if (arp.gate_left < 64) arp.gate_left = 64;
}

/* ---- audio render interrupt (64 samples = 2 ms) ---- */
static void render(int16_t *out, int n) {
    static float wet_now, wet_prev, half_in;
    static int alt;

    /* Per-block precomputed voice coefficients */
    float v_car_inc[VOICES], v_mod_inc[VOICES], v_lfsr_inc[VOICES];
    float v_att_c[VOICES], v_dec_c[VOICES], v_rel_c[VOICES], v_fm_dec[VOICES], v_p_dec[VOICES];
    float v_comb_delay[VOICES], v_comb_fb[VOICES], v_comb_mix[VOICES];
    float v_ap_a[VOICES], v_disp_mix[VOICES], v_disp_fb_g[VOICES];
    float v_fm_depth[VOICES], v_fm_env_amt[VOICES], v_wave[VOICES], v_noise[VOICES];
    float v_svf_mode[VOICES], v_lfo_val[VOICES], v_sustain[VOICES];

    float block_rate = SR / (float)JT_AUDIO_BLOCK;  /* 500 Hz */
    float loop_amt = P.loop_env;

    for (int i = 0; i < VOICES; i++) {
        voice_t *v = &voices[i];
        if (!v->active) continue;
        const dna_t *d = &v->dna;

        /* Alien LFO (block rate): sine warble -> S&H darkpsy chatter */
        float lfo_g = d->g[G_LFO_MOD];
        float lfo_hz = 0.45f * jt_exp2(lfo_g * 6.4f);   /* 0.45 .. 38 Hz */
        v->lfo_ph += lfo_hz / block_rate;
        if (v->lfo_ph >= 1.0f) {
            v->lfo_ph -= (float)(int)v->lfo_ph;
            v->lfo_held = audio_noise();
        }
        float lfo_sine = jt_sin(wrap01(v->lfo_ph));
        float sh_blend = clampf((lfo_g - 0.58f) * 2.6f, 0.0f, 1.0f);
        float lfo_raw = lfo_sine * (1.0f - sh_blend) + v->lfo_held * sh_blend;
        float lfo_depth = (lfo_g > 0.06f) ? (lfo_g * lfo_g) : 0.0f;
        v_lfo_val[i] = lfo_raw * lfo_depth;

        /* Bipolar pitch sweep: <0.5 down psy-laser zap, >0.5 up alien swoop */
        float ps = (d->g[G_PITCH_ENV] - 0.5f) * 2.0f;
        if (absf(ps) < 0.07f) ps = 0.0f;
        float sweep_semi = (ps < 0.0f) ? (-ps * 36.0f * v->p_env) : (-ps * 24.0f * v->p_env);
        float lfo_semi = v_lfo_val[i] * (2.4f + 4.0f * sh_blend);
        float fc = jt_note_hz(clampf(v->note + sweep_semi + lfo_semi, 18.0f, 114.0f));
        fc = clampf(fc, 22.0f, 7500.0f);
        v_car_inc[i] = fc / SR;

        /* FM modulator ratio: sub-octave 0.16x..0.5x -> harmonic -> 6.5x metallic */
        float rg = d->g[G_OSC_RATIO];
        float ratio = (rg < 0.12f)
            ? (0.14f + rg * 2.0f)
            : (0.25f * jt_exp2(rg * 4.70f));
        float fmod = clampf(fc * ratio, 4.0f, 11500.0f);
        v_mod_inc[i] = fmod / SR;

        /* Pitch-tracked clocked LFSR frequency */
        v_lfsr_inc[i] = clampf(fc * (3.5f + 10.0f * d->g[G_NOISE]) / SR, 0.01f, 0.49f);

        /* Envelopes (attack, decay, release, FM decay, pitch sweep decay) */
        float att_ms = 1.0f + 520.0f * d->g[G_ENV_ATT] * d->g[G_ENV_ATT];
        float dec_ms = (45.0f + 2200.0f * d->g[G_ENV_DEC] * d->g[G_ENV_DEC]) * P.decay_mul;
        if (loop_amt > 0.15f) {
            /* West-Coast looping envelope: shorter punchy cycles that re-trigger while held */
            float speed = 1.0f / (1.0f + loop_amt * 5.0f);
            att_ms = clampf(att_ms * speed, 1.0f, 180.0f);
            dec_ms = clampf(dec_ms * speed, 28.0f, 600.0f);
            v_sustain[i] = 0.0f;
        } else {
            v_sustain[i] = 0.52f;
        }
        v_att_c[i] = 1.0f / (1.0f + att_ms * SR * (1.0f / 3000.0f));
        v_dec_c[i] = 1.0f / (1.0f + dec_ms * SR * (1.0f / 3000.0f));
        v_rel_c[i] = 1.0f / (1.0f + clampf(dec_ms * 0.72f, 35.0f, 1800.0f) * SR * (1.0f / 3000.0f));

        float fm_ms = 22.0f + 580.0f * d->g[G_ENV_DEC] * d->g[G_ENV_DEC];
        v_fm_dec[i] = 1.0f - (1.0f / (1.0f + fm_ms * SR * (1.0f / 3000.0f)));
        float p_ms = 26.0f + 140.0f * d->g[G_ENV_DEC];
        v_p_dec[i] = 1.0f - (1.0f / (1.0f + p_ms * SR * (1.0f / 3000.0f)));

        v_fm_depth[i] = d->g[G_FM_DEPTH] * 2.1f;
        v_fm_env_amt[i] = d->g[G_FM_ENV] * 3.2f;
        v_wave[i] = d->g[G_OSC_WAVE];
        v_noise[i] = d->g[G_NOISE] * 0.58f;

        /* Saturating JP-8000 comb resonator tuned to carrier (octave-wrapped into 4..248 samples) */
        float c_per = SR / fc;
        while (c_per > 246.0f) c_per *= 0.5f;
        while (c_per < 6.0f) c_per *= 2.0f;
        v_comb_delay[i] = clampf(c_per, 4.0f, (float)(COMB_LEN - 4));
        float cfb_g = d->g[G_COMB_FB];
        v_comb_fb[i] = (cfb_g < 0.5f)
            ? -(0.32f + (0.5f - cfb_g) * 1.08f)
            : +(0.32f + (cfb_g - 0.5f) * 1.08f);
        v_comb_mix[i] = d->g[G_COMB_MIX] * 0.78f;

        /* 16-stage allpass laser phase disperser */
        float f_disp = 170.0f * jt_exp2(d->g[G_DISP_FREQ] * 4.8f); /* 170 .. 4730 Hz */
        float w = 3.14159265f * f_disp * (1.0f / SR);
        float w2 = w * w;
        float t = w * (1.0f + w2 * (0.33333333f + w2 * 0.13333333f));
        v_ap_a[i] = clampf((1.0f - t) / (1.0f + t), -0.88f, 0.90f);
        float damt = clampf(d->g[G_DISP_AMT] + (P.fx_boost ? 0.30f : 0.0f), 0.0f, 1.0f);
        v_disp_mix[i] = damt;
        v_disp_fb_g[i] = (damt > 0.30f) ? ((damt - 0.30f) * 0.56f) : 0.0f;

        /* Pre-analog digital SVF (cutoff modulated by FM env + alien LFO) */
        float cut_norm = clampf(d->g[G_SVF_CUT] + 0.28f * v->fm_env + 0.26f * v_lfo_val[i], 0.04f, 0.99f);
        float svf_hz = 90.0f * jt_exp2(cut_norm * 6.95f);  /* 90 Hz .. 11.1 kHz */
        float svf_res = clampf(d->g[G_SVF_RES] * 0.88f, 0.0f, 0.88f);
        jt_svf_set(&v->svf, svf_hz, svf_res, SR);
        v_svf_mode[i] = d->g[G_SVF_MODE];
    }

    float block_peak = 0.0f;

    for (int i = 0; i < n; i++) {
        samples++;

        /* Sample-accurate Spore Arp clock */
        if (arp_on) {
            if (arp.gate_left > 0 && --arp.gate_left == 0) {
                arp_release_voices();
            }
            if (--arp.step_left <= 0) {
                arp.step_left += (int32_t)P.step_samples;
                if (arp.step_left < 64) arp.step_left = 64;
                arp_trigger_step();
            }
        }

        float mix = 0.0f;

        for (int vi = 0; vi < VOICES; vi++) {
            voice_t *v = &voices[vi];
            if (!v->active) continue;

            /* Amp envelope with optional West-Coast looping */
            switch (v->env_stage) {
            case 1:
                v->amp_env += (1.18f - v->amp_env) * v_att_c[vi];
                if (v->amp_env >= 1.0f) { v->amp_env = 1.0f; v->env_stage = 2; }
                break;
            case 2:
                v->amp_env += (v_sustain[vi] - v->amp_env) * v_dec_c[vi];
                if (loop_amt > 0.15f && v->held && v->amp_env < 0.07f) {
                    /* Re-trigger AD loop + FM/pitch zap! */
                    v->env_stage = 1;
                    v->fm_env = 0.92f;
                    v->p_env = 0.85f;
                    if (v->branch_idx >= 0 && v->branch_idx < BRANCHES)
                        branch_pulse[v->branch_idx] = 0.02f;
                }
                break;
            case 3:
                v->amp_env -= v->amp_env * v_rel_c[vi];
                if (v->amp_env < 0.0004f) {
                    v->amp_env = 0.0f;
                    v->env_stage = 0;
                    v->active = 0;
                    v->energy = 0.0f;
                    continue;
                }
                break;
            default:
                v->active = 0;
                continue;
            }

            v->fm_env *= v_fm_dec[vi];
            v->p_env *= v_p_dec[vi];

            /* 2-Op FM Oscillator */
            float mph = v->mod_ph + v_mod_inc[vi];
            if (mph >= 1.0f) mph -= 1.0f;
            v->mod_ph = mph;
            float mod = jt_sin(mph);

            float cph = v->car_ph + v_car_inc[vi];
            if (cph >= 1.0f) cph -= 1.0f;
            v->car_ph = cph;
            float fm_idx = v_fm_depth[vi] + v_fm_env_amt[vi] * v->fm_env;
            float ph = wrap01(cph + mod * fm_idx * 0.16f);

            /* Continuous Phase-Distortion -> West-Coast Wavefolder */
            float w = v_wave[vi];
            float sig;
            if (w <= 0.5f) {
                float k = 0.5f - w * 0.84f;     /* 0.50 -> 0.08 */
                float pd = (ph < k) ? (0.5f * ph / k) : (0.5f + 0.5f * (ph - k) / (1.0f - k));
                if (pd >= 1.0f) pd = 0.9999f;
                sig = jt_sin(pd);
            } else {
                float k = 0.08f;
                float pd = (ph < k) ? (0.5f * ph / k) : (0.5f + 0.5f * (ph - k) / (1.0f - k));
                if (pd >= 1.0f) pd = 0.9999f;
                float base_w = jt_sin(pd);
                float fold = 1.0f + (w - 0.5f) * 4.6f;
                sig = jt_sin(wrap01(base_w * fold * 0.25f));
            }

            /* Clocked 9-bit LFSR + white alien grit */
            if (v_noise[vi] > 0.01f) {
                v->lfsr_ph += v_lfsr_inc[vi];
                if (v->lfsr_ph >= 1.0f) {
                    v->lfsr_ph -= 1.0f;
                    uint16_t lsb = v->lfsr & 1u;
                    v->lfsr >>= 1;
                    if (lsb) v->lfsr ^= 0x110u;
                    v->lfsr_out = (v->lfsr & 1u) ? 1.0f : -1.0f;
                }
                float grit = 0.65f * v->lfsr_out + 0.35f * audio_noise();
                sig = sig * (1.0f - v_noise[vi] * 0.45f) + grit * v_noise[vi];
            }

            /* Short JP-8000 saturating comb resonator (256-sample float line) */
            if (v_comb_mix[vi] > 0.015f) {
                uint16_t cw = v->comb_w;
                float dly = v_comb_delay[vi];
                int di = (int)dly;
                float fr = dly - (float)di;
                float c0 = v->comb[(cw - (uint16_t)di) & COMB_MASK];
                float c1 = v->comb[(cw - (uint16_t)(di + 1)) & COMB_MASK];
                float cr = c0 + (c1 - c0) * fr;
                v->comb_lp += (cr - v->comb_lp) * 0.55f;
                float cin = jt_softclip(sig + v->comb_lp * v_comb_fb[vi]);
                v->comb[cw] = cin;
                v->comb_w = (uint16_t)((cw + 1u) & COMB_MASK);
                sig = sig * (1.0f - v_comb_mix[vi] * 0.5f) + cr * v_comb_mix[vi] * 0.72f;
            }

            /* 16-stage cascaded allpass laser phase disperser (4x unrolled for Cortex-M4) */
            if (v_disp_mix[vi] > 0.02f) {
                float a = v_ap_a[vi];
                float x = sig + v->disp_fb * v_disp_fb_g[vi];
                float *z = v->disp_z;
                for (int s = 0; s < DISP_STAGES; s += 4) {
                    float z0 = z[s],     vp0 = x - a * z0; x = a * vp0 + z0; z[s]     = vp0;
                    float z1 = z[s + 1], vp1 = x - a * z1; x = a * vp1 + z1; z[s + 1] = vp1;
                    float z2 = z[s + 2], vp2 = x - a * z2; x = a * vp2 + z2; z[s + 2] = vp2;
                    float z3 = z[s + 3], vp3 = x - a * z3; x = a * vp3 + z3; z[s + 3] = vp3;
                }
                v->disp_fb = jt_softclip(x);
                sig = sig * (1.0f - v_disp_mix[vi]) + x * v_disp_mix[vi];
            }

            /* Pre-analog digital SVF with continuous LP -> BP -> HP morph */
            jt_svf_next(&v->svf, sig * 0.75f);
            float sm = v_svf_mode[vi];
            float f_out;
            if (sm <= 0.5f) {
                float t = sm * 2.0f;
                f_out = v->svf.low * (1.0f - t) + v->svf.band * t * 1.25f;
            } else {
                float t = (sm - 0.5f) * 2.0f;
                /* Keep a touch of bandpass body in HP so extreme mutant branches stay audible */
                f_out = v->svf.band * (1.25f - 0.95f * t) + v->svf.high * (0.85f * t);
            }

            /* DC blocker + gentle saturation + amp envelope */
            float y = f_out - v->dc_x + 0.995f * v->dc_y;
            v->dc_x = f_out;
            v->dc_y = y;
            y = jt_softclip(y * 1.25f) * v->amp_env * v->vel;

            float ay = absf(y);
            if (ay > v->energy) v->energy += (ay - v->energy) * 0.22f;
            else v->energy *= 0.9985f;

            mix += y;
        }

        float dry = mix * 0.62f;

        /* Shared 16 kHz reverb (every second sample) */
        float y;
        if (alt ^= 1) {
            half_in = dry;
            y = dry + 0.5f * (wet_prev + wet_now) * P.rev_mix;
        } else {
            wet_prev = wet_now;
            wet_now = jt_reverb_next(&reverb, 0.5f * (half_in + dry));
            y = dry + wet_prev * P.rev_mix;
        }

        y = jt_softclip(y * 1.05f);
        float ay = absf(y);
        if (ay > block_peak) block_peak = ay;
        out[i] = (int16_t)(y * 28800.0f);
    }

    /* Update visual envelopes & traveling spore pulses once per 2 ms block */
    if (block_peak > master_env) master_env += (block_peak - master_env) * 0.30f;
    else master_env *= 0.93f;

    for (int k = 0; k < BRANCHES; k++) {
        float best_e = 0.0f;
        for (int i = 0; i < VOICES; i++) {
            if (voices[i].active && voices[i].branch_idx == k && voices[i].energy > best_e)
                best_e = voices[i].energy;
        }
        if (best_e > branch_energy[k]) branch_energy[k] = best_e;
        else branch_energy[k] *= 0.92f;
        if (branch_energy[k] < 0.005f) branch_energy[k] = 0.0f;

        if (branch_pulse[k] > 0.0f) {
            branch_pulse[k] += 0.055f;
            if (branch_pulse[k] >= 1.0f) branch_pulse[k] = 0.0f;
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

static void draw_orb(int cx, int cy, int r) {
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 <= r * r) jt_oled_pixel(cx + dx, cy + dy, true);
        }
    }
}

static void draw_ring(int cx, int cy, float rx, float ry, int dots, float phase) {
    for (int i = 0; i < dots; i++) {
        float a = wrap01((float)i / (float)dots + phase);
        int px = cx + (int)(cos01(a) * rx + 0.5f);
        int py = cy + (int)(jt_sin(a) * ry + 0.5f);
        jt_oled_pixel(px, py, true);
    }
}

/* Centerpiece: Live Glowing 16-Tendril Alien Spore Organism! */
static void draw_main(uint32_t ms, uint16_t stable, int last_branch, uint8_t last_note,
                      bool seed_flash, uint32_t burst_until, const char *toast) {
    const int cx = 64, cy = 16;
    float t_sec = (float)(ms % 60000u) * 0.001f;
    float env = clampf(master_env, 0.0f, 1.0f);

    /* ---- 16 radiating curved/segmented alien tendrils ---- */
    float gr = st.growth;
    for (int k = 0; k < BRANCHES; k++) {
        bool held = (stable & JT_KEYBOARD_BIT(k)) != 0;
        float e = branch_energy[k];
        bool lit = held || e > 0.10f;

        /* Even angular spacing around the bulb + gentle organic LFO sway */
        float base_ang = (float)k * (1.0f / (float)BRANCHES) + 0.03125f;
        float sway = (0.014f + 0.016f * absf(mut[k].g[G_LFO_MOD]))
                   * jt_sin(wrap01(t_sec * (0.42f + 0.14f * (float)(k & 3)) + (float)k * 0.17f));
        float ang = wrap01(base_ang + sway);
        float curl = mut[k].g[G_OSC_WAVE] * 0.048f * (0.35f + 0.65f * gr);

        /* Length scales smoothly with growth (0% -> buds on bulb, 100% -> full alien fronds) */
        float len = 0.08f + gr * (0.58f + 0.34f * branch_mag[k]);
        if (lit) len = clampf(len + 0.10f * e, 0.15f, 1.05f);

        float rx_root = 4.2f, ry_root = 3.0f;
        float rx_tip = 5.5f + len * 22.5f;      /* reaches up to +/- 28 px horizontally (x = 36..92) */
        float ry_tip = 3.8f + len * 10.8f;      /* reaches up to +/- 14.6 px vertically (y = 1..30) */
        float rx_mid = rx_root + (rx_tip - rx_root) * 0.56f;
        float ry_mid = ry_root + (ry_tip - ry_root) * 0.56f;

        int x0 = cx + (int)(cos01(ang) * rx_root + (cos01(ang) >= 0.0f ? 0.5f : -0.5f));
        int y0 = cy + (int)(jt_sin(ang) * ry_root + (jt_sin(ang) >= 0.0f ? 0.5f : -0.5f));
        float mid_a = wrap01(ang + curl);
        int xm = cx + (int)(cos01(mid_a) * rx_mid + (cos01(mid_a) >= 0.0f ? 0.5f : -0.5f));
        int ym = cy + (int)(jt_sin(mid_a) * ry_mid + (jt_sin(mid_a) >= 0.0f ? 0.5f : -0.5f));
        float tip_a = wrap01(ang - curl * 0.45f);
        int xt = cx + (int)(cos01(tip_a) * rx_tip + (cos01(tip_a) >= 0.0f ? 0.5f : -0.5f));
        int yt = cy + (int)(jt_sin(tip_a) * ry_tip + (jt_sin(tip_a) >= 0.0f ? 0.5f : -0.5f));

        if (yt < 1) yt = 1;
        if (yt > 30) yt = 30;
        if (xt < 35) xt = 35;
        if (xt > 93) xt = 93;

        /* Draw segmented tendril */
        jt_oled_line(x0, y0, xm, ym, true);
        jt_oled_line(xm, ym, xt, yt, true);

        if (lit) {
            /* Bold glowing tendril when touched or fired by Spore Arp */
            jt_oled_line(x0, y0 + (y0 < cy ? 1 : -1), xm, ym, true);
            jt_oled_line(xm, ym + (ym < cy ? 1 : -1), xt, yt, true);
            /* Pulsing glowing spore-orb at tip */
            int orb_r = (e > 0.35f || held) ? 2 : 1;
            draw_orb(xt, yt, orb_r);
            /* Halo pixels when peaking */
            if (e > 0.55f) {
                jt_oled_pixel(xt - 3, yt, true);
                jt_oled_pixel(xt + 3, yt, true);
                jt_oled_pixel(xt, yt - 3, true);
                jt_oled_pixel(xt, yt + 3, true);
            }
        } else if (gr > 0.12f) {
            /* Resting spore bud at tendril tip */
            jt_oled_pixel(xt, yt, true);
            if ((k & 1) == 0 || gr > 0.45f) {
                jt_oled_pixel(xt + (xt >= cx ? 1 : -1), yt, true);
            }
        }

        /* Traveling spore-orb shooting down the tendril on trigger */
        float p = branch_pulse[k];
        if (p > 0.0f) {
            int px, py;
            if (p < 0.5f) {
                float u = p * 2.0f;
                px = x0 + (int)((float)(xm - x0) * u);
                py = y0 + (int)((float)(ym - y0) * u);
            } else {
                float u = (p - 0.5f) * 2.0f;
                px = xm + (int)((float)(xt - xm) * u);
                py = ym + (int)((float)(yt - ym) * u);
            }
            rect_fill(px - 1, py - 1, 2, 2, true);
        }
    }

    /* ---- Central pulsing alien Seed Bulb ---- */
    float beat = 0.5f + 0.5f * jt_sin(wrap01(t_sec * 0.85f));
    float rx_b = 4.2f + 1.8f * env + 0.4f * beat + (seed_flash ? 1.5f : 0.0f);
    float ry_b = 3.2f + 1.3f * env + 0.3f * beat + (seed_flash ? 1.1f : 0.0f);

    /* Clear interior behind bulb for crisp contrast against tendrils */
    int irx = (int)(rx_b + 0.5f), iry = (int)(ry_b + 0.5f);
    for (int dy = -iry; dy <= iry; dy++) {
        for (int dx = -irx; dx <= irx; dx++) {
            float nx = (float)dx / rx_b;
            float ny = (float)dy / ry_b;
            float r2 = nx * nx + ny * ny;
            if (r2 <= 1.0f) {
                bool rim = (r2 > 0.52f);
                bool core = (r2 < 0.16f) && (env > 0.18f || seed_flash || ((dx + dy) & 1) == 0);
                jt_oled_pixel(cx + dx, cy + dy, rim || core);
            }
        }
    }

    /* Expanding spore-burst ring after PLANT */
    if (ms < burst_until) {
        float prog = 1.0f - (float)(burst_until - ms) * (1.0f / 700.0f);
        draw_ring(cx, cy, 5.0f + prog * 26.0f, 3.5f + prog * 12.0f, 20, prog * 0.25f);
    }

    /* ---- Left HUD (x = 0..33): Generation, Mode, Starter/Status ---- */
    char buf[16], *p, *end = buf + sizeof buf - 1;
    p = append_str(buf, "G", end);
    if (st.gen < 10) p = append_str(p, "0", end);
    append_int(p, st.gen, end);
    jt_oled_text(0, 0, buf);

    /* Mode badge (GROW or PLAY) */
    if (st.play_mode) {
        rect_fill(0, 10, 34, 11, false);
        rect_frame(0, 10, 34, 11);
        jt_oled_text(1, 12, "PLAY");
    } else {
        jt_oled_text(0, 12, "GROW");
    }

    /* Bottom-left: active FX/ARP or starter short name */
    if (arp_on) jt_oled_text(0, 24, "ARP*");
    else if (st.fx_boost) jt_oled_text(0, 24, "FX++");
    else jt_oled_text(0, 24, STARTER_SHORT[st.starter_idx]);

    /* ---- Right HUD (x = 95..127): Growth %, Active Branch/Note, Audio Meter ---- */
    int gpct = (int)(st.growth * 100.0f + 0.5f);
    p = append_int(buf, gpct, end);
    append_str(p, "%", end);
    int gx = (gpct >= 100) ? 96 : (gpct >= 10) ? 104 : 112;
    jt_oled_text(gx, 0, buf);

    if (seed_flash) {
        jt_oled_text(96, 12, "SEED");
    } else if (st.play_mode) {
        int pc = last_note % 12;
        int oct = (int)(last_note / 12) - 1;
        p = append_str(buf, NOTE_NAME[pc], end);
        append_int(p, oct, end);
        jt_oled_text(100, 12, buf);
    } else if (last_branch >= 0) {
        p = append_str(buf, "B", end);
        if (last_branch + 1 < 10) p = append_str(p, "0", end);
        append_int(p, last_branch + 1, end);
        jt_oled_text(104, 12, buf);
    } else {
        jt_oled_text(96, 12, "SEED");
    }

    /* Compact audio activity / spore energy bar at bottom right */
    rect_frame(96, 24, 31, 6);
    int mfill = (int)(clampf(env * 1.4f, 0.0f, 1.0f) * 27.0f + 0.5f);
    if (mfill > 0) rect_fill(98, 26, mfill, 2, true);

    /* ---- Toast banner overlay at top (keeps organism visible below) ---- */
    if (toast) {
        rect_fill(0, 0, 128, 11, false);
        rect_frame(0, 0, 128, 11);
        jt_oled_text(3, 2, toast);
    }
}

static void draw_modifier(int mod, const int owns[2], int save_pct) {
    char line[20], *p, *end = line + sizeof line - 1;

    if (save_pct >= 0) {
        jt_oled_text(0, 0, "SAVE SPORE");
        draw_bar(0, 12, 128, 10, (float)save_pct * 0.01f, true);
        jt_oled_text(0, 24, "HOLD TO CONFIRM");
        return;
    }

    switch (mod) {
    case BTN_OSC:
        jt_oled_text(0, 0, "PLANT: TOUCH KEY");
        jt_oled_text(0, 11, "FM");
        draw_bar(36, 11, 92, 7, st.seed.g[G_FM_DEPTH], owns[0] != 0);
        jt_oled_text(0, 22, "SWP");
        draw_bar(36, 22, 92, 7, st.seed.g[G_PITCH_ENV], owns[1] != 0);
        break;
    case BTN_LFO:
        p = append_str(line, "SEED ", end);
        append_str(p, STARTER_NAME[st.starter_idx], end);
        jt_oled_text(0, 0, line);
        jt_oled_text(104, 0, "1-8");
        jt_oled_text(0, 11, "FX");
        draw_bar(36, 11, 92, 7, st.seed.g[G_DISP_AMT], owns[0] != 0);
        jt_oled_text(0, 22, "WRB");
        draw_bar(36, 22, 92, 7, st.seed.g[G_LFO_MOD], owns[1] != 0);
        break;
    case BTN_FILTER:
        p = append_str(line, "FX  SCL ", end);
        append_str(p, SCALE_NAME[st.scale], end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 11, "MIX");
        draw_bar(36, 11, 92, 7, st.rev_mix, owns[0] != 0);
        jt_oled_text(0, 22, "SIZ");
        draw_bar(36, 22, 92, 7, st.rev_size, owns[1] != 0);
        break;
    case BTN_AMP:
        p = append_str(line, "ENV    OCT ", end);
        if (st.octave > 0) p = append_str(p, "+", end);
        append_int(p, st.octave, end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 11, "DEC");
        draw_bar(36, 11, 92, 7, st.decay_scale, owns[0] != 0);
        jt_oled_text(0, 22, "LOP");
        draw_bar(36, 22, 92, 7, st.loop_env, owns[1] != 0);
        break;
    case BTN_ARP:
        p = append_str(line, "ARP ", end);
        p = append_str(p, ARP_NAME[st.arp_pat], end);
        p = append_str(p, " ", end);
        append_int(p, st.bpm, end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 11, "PAT");
        draw_bar(36, 11, 92, 7, (float)st.arp_pat / (float)(ARP_PATS - 1), owns[0] != 0);
        jt_oled_text(0, 22, "GAT");
        draw_bar(36, 22, 92, 7, st.arp_gate, owns[1] != 0);
        break;
    default:
        p = append_str(line, "GEN ", end);
        p = append_int(p, st.gen, end);
        p = append_str(p, "  UNDO:", end);
        append_int(p, undo_count, end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 11, "TAP: UNDO PLANT");
        jt_oled_text(0, 22, "HOLD SEL: SAVE");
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

/* Per-key debouncer: 2 hits to press, 3 empty reads to release. */
static uint16_t debounce_keys(uint16_t raw) {
    static uint16_t stable;
    static uint8_t cnt[BRANCHES];
    for (int k = 0; k < BRANCHES; k++) {
        uint16_t b = JT_KEYBOARD_BIT(k);
        bool on = (raw & b) != 0, was = (stable & b) != 0;
        if (on == was) cnt[k] = 0;
        else if (++cnt[k] >= (on ? 2 : 3)) { stable ^= b; cnt[k] = 0; }
    }
    return stable;
}

static void load_starter(int idx, bool record_undo) {
    if (record_undo) push_undo();
    st.starter_idx = (uint8_t)(idx % STARTERS);
    copy_dna(&st.seed, &STARTER_DNA[st.starter_idx]);
    st.gen = 1;
    st.growth = 0.42f;
    st.mut_seed = 0x51C0DE17u ^ ((uint32_t)(st.starter_idx + 1) * 0x9E3779B9u) ^ samples;
    rebuild_mutations();
}

static void sanitize_state(void) {
    for (int g = 0; g < GENES; g++) {
        float v = st.seed.g[g];
        if (!(v >= 0.0f && v <= 1.0f)) v = 0.5f;    /* catches NaN too */
        st.seed.g[g] = v;
    }
    if (st.gen < 1 || st.gen > 999) st.gen = 1;
    if (st.starter_idx >= STARTERS) st.starter_idx = SEED_LASER;
    if (st.play_mode > 1) st.play_mode = 0;
    if (st.scale >= SCALES) st.scale = SCALE_HIJAZ;
    if (st.arp_pat >= ARP_PATS) st.arp_pat = ARP_UP;
    if (st.fx_boost > 1) st.fx_boost = 0;
    if (st.octave < -1 || st.octave > 1) st.octave = 0;
    if (st.bpm < 70 || st.bpm > 165) st.bpm = 128;
    if (!(st.growth >= 0.0f && st.growth <= 1.0f)) st.growth = 0.42f;
    if (!(st.rev_mix >= 0.0f && st.rev_mix <= 1.0f)) st.rev_mix = 0.34f;
    if (!(st.rev_size >= 0.0f && st.rev_size <= 1.0f)) st.rev_size = 0.58f;
    if (!(st.decay_scale >= 0.0f && st.decay_scale <= 1.0f)) st.decay_scale = 0.50f;
    if (!(st.loop_env >= 0.0f && st.loop_env <= 1.0f)) st.loop_env = 0.0f;
    if (!(st.arp_gate >= 0.0f && st.arp_gate <= 1.0f)) st.arp_gate = 0.55f;
}

int main(void) {
    uint8_t btn_held = 0, leds = 0xFF, ev[4];
    uint16_t touched = 0;
    int32_t enc_last;
    int anchor[2], owns[2] = {0, 0};
    float filter_knob[2] = {0.90f, 0.08f};      /* open analog filter on boot */
    int last_mod = -1;
    int active_btn = -1;
    uint32_t btn_down_ms = 0;
    bool btn_acted = false;
    bool sel_down = false, sel_acted = false;
    uint32_t sel_down_ms = 0;
    bool saving = false;
    uint32_t save_since = 0;
    uint32_t polled = 0;
    uint32_t toast_until = 0, burst_until = 0, seed_flash_until = 0;
    static char toast_buf[18];
    int last_branch = -1;
    uint8_t last_note = 50;
    bool seeded_rng = false;

    jt_init();
    copy_dna(&st.seed, &STARTER_DNA[SEED_LASER]);
    if (jt_store_load(STORE_AT, STORE_TAG, &st, sizeof st)) {
        sanitize_state();
    }
    rebuild_mutations();
    sync_params();
    jt_filter(900, 80);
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

        /* Incoming MIDI (USB or JT-4000M DIN socket) plays the bred Seed DNA polyphonically */
        while (jt_midi_get(ev)) {
            int kind = ev[0] & 0x0F;
            uint8_t d1 = ev[2], d2 = ev[3];
            if (kind == 9 && d2 > 0) {
                float vel = 0.35f + 0.65f * ((float)d2 * (1.0f / 127.0f));
                jt_irq_off();
                trigger_voice(-2, d1, vel, &st.seed, false);
                jt_irq_on();
                last_note = d1;
                seed_flash_until = ms + 200u;
            } else if (kind == 8 || (kind == 9 && d2 == 0)) {
                release_midi_note(d1);
            } else if (kind == 0xB) {
                if (d1 == 74) filter_knob[0] = (float)d2 * (1.0f / 127.0f);
                else if (d1 == 71) filter_knob[1] = (float)d2 * (1.0f / 127.0f);
                else if (d1 == 1) st.growth = (float)d2 * (1.0f / 127.0f);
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
            uint16_t up = (uint16_t)(touched & ~stable);
            touched = stable;

            if (!seeded_rng && (down || pressed)) {
                uint32_t ent = samples ^ ((uint32_t)jt_pot(JT_ADC_CUTOFF) << 12) ^ jt_pot(JT_ADC_RESONANCE);
                audio_rng ^= ent;
                if (!audio_rng) audio_rng = 0xA5A55A5Au;
                arp.rng ^= ent;
                seeded_rng = true;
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
                                /* MUTATE: reroll all 16 branch vectors while keeping current seed */
                                st.mut_seed ^= samples ^ 0xA341316Cu;
                                xorshift32(&st.mut_seed);
                                rebuild_mutations();
                                append_str(tp, "MUTATED BRANCHES", te);
                                break;
                            case BTN_LFO:
                                /* Next starter spore */
                                load_starter((st.starter_idx + 1) % STARTERS, true);
                                tp = append_str(tp, "SEED: ", te);
                                append_str(tp, STARTER_NAME[st.starter_idx], te);
                                jt_irq_off();
                                trigger_voice(-1, scale_note(0), 0.92f, &st.seed, false);
                                jt_irq_on();
                                seed_flash_until = ms + 320u;
                                break;
                            case BTN_FILTER:
                                st.fx_boost = !st.fx_boost;
                                sync_params();
                                append_str(tp, st.fx_boost ? "FX BOOST ON" : "FX BOOST OFF", te);
                                break;
                            case BTN_AMP:
                                st.play_mode = !st.play_mode;
                                sync_params();
                                append_str(tp, st.play_mode ? "MODE: PLAY SEED" : "MODE: GROW BULB", te);
                                break;
                            case BTN_ARP:
                                arp_on = !arp_on;
                                if (arp_on) {
                                    jt_irq_off();
                                    arp.step = 0;
                                    arp.step_left = 0;
                                    arp.gate_left = 0;
                                    jt_irq_on();
                                    tp = append_str(tp, "ARP: ", te);
                                    append_str(tp, ARP_NAME[st.arp_pat], te);
                                } else {
                                    jt_irq_off();
                                    arp_release_voices();
                                    jt_irq_on();
                                    append_str(tp, "SPORE ARP OFF", te);
                                }
                                break;
                            case BTN_SETTINGS:
                                /* UNDO PLANT (4-level undo stack) */
                                if (undo_count > 0) {
                                    int idx = --undo_count;
                                    copy_dna(&st.seed, &undo_stack[idx].seed);
                                    st.mut_seed = undo_stack[idx].mut_seed;
                                    st.gen = undo_stack[idx].gen;
                                    st.starter_idx = undo_stack[idx].starter_idx;
                                    st.growth = undo_stack[idx].growth;
                                    rebuild_mutations();
                                    tp = append_str(tp, "UNDO -> GEN ", te);
                                    append_int(tp, st.gen, te);
                                    jt_irq_off();
                                    trigger_voice(-1, scale_note(0), 0.88f, &st.seed, false);
                                    jt_irq_on();
                                    seed_flash_until = ms + 320u;
                                } else {
                                    append_str(tp, "UNDO EMPTY", te);
                                }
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

            /* SELECT press: tap auditions central Seed; SETTINGS + hold SELECT saves to EEPROM */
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
                    jt_irq_off();
                    trigger_voice(-1, scale_note(0), 0.95f, &st.seed, false);
                    jt_irq_on();
                    last_branch = -1;
                    last_note = scale_note(0);
                    seed_flash_until = ms + 380u;
                }
                sel_down = false;
                saving = false;
            }

            /* 1-second EEPROM save countdown */
            if (saving) {
                if (mod != BTN_SETTINGS || !(now & 64)) {
                    saving = false;
                } else if (ms - save_since >= SAVE_HOLD_MS) {
                    bool ok = jt_store_save(STORE_AT, STORE_TAG, &st, sizeof st);
                    append_str(toast_buf, ok ? "SPORE SAVED!" : "SAVE FAILED", toast_buf + sizeof toast_buf - 1);
                    toast_until = ms + 900u;
                    saving = false;
                }
            }

            /* SELECT encoder turn (8 counts per click, keep remainder) */
            int steps = (int)((jt_encoder() - enc_last) / 8);
            if (steps) {
                enc_last += steps * 8;
                if (sel_down) sel_acted = true;
                if (mod < 0) {
                    /* Main SELECT turn: GROWTH RADIUS (0% .. 100%) */
                    st.growth = clampf(st.growth + 0.05f * (float)steps, 0.0f, 1.0f);
                } else {
                    btn_acted = true;
                    switch (mod) {
                    case BTN_OSC:
                        st.seed.g[G_OSC_RATIO] = clampf(st.seed.g[G_OSC_RATIO] + 0.04f * (float)steps, 0.0f, 1.0f);
                        break;
                    case BTN_LFO:
                        load_starter(((int)st.starter_idx + steps % STARTERS + STARTERS) % STARTERS, true);
                        break;
                    case BTN_FILTER:
                        st.scale = (uint8_t)(((int)st.scale + steps % SCALES + SCALES) % SCALES);
                        break;
                    case BTN_AMP: {
                        int oct = st.octave + steps;
                        st.octave = (int8_t)(oct < -1 ? -1 : oct > 1 ? 1 : oct);
                        break;
                    }
                    case BTN_ARP: {
                        int bpm = (int)st.bpm + steps * 5;
                        st.bpm = (uint8_t)(bpm < 70 ? 70 : bpm > 165 ? 165 : bpm);
                        sync_params();
                        break;
                    }
                    default:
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
                    case BTN_OSC:
                        if (i == 0) st.seed.g[G_FM_DEPTH] = v;
                        else st.seed.g[G_PITCH_ENV] = v;
                        params_dirty = false;
                        break;
                    case BTN_LFO:
                        if (i == 0) {
                            st.seed.g[G_DISP_AMT] = v;
                            st.seed.g[G_COMB_MIX] = clampf(v * 0.85f, 0.0f, 0.90f);
                        } else {
                            st.seed.g[G_LFO_MOD] = v;
                        }
                        params_dirty = false;
                        break;
                    case BTN_FILTER:
                        if (i == 0) st.rev_mix = v;
                        else st.rev_size = v;
                        break;
                    case BTN_AMP:
                        if (i == 0) st.decay_scale = v;
                        else st.loop_env = v;
                        break;
                    case BTN_ARP:
                        if (i == 0) {
                            int pi = (int)(v * (float)ARP_PATS);
                            if (pi >= ARP_PATS) pi = ARP_PATS - 1;
                            st.arp_pat = (uint8_t)pi;
                        } else {
                            st.arp_gate = v;
                        }
                        break;
                    default:
                        params_dirty = false;
                        break;
                    }
                }
            }
            if (params_dirty) sync_params();

            /* Drive real hardware analog filter directly (full 0..1000 resonance range!) */
            jt_filter((uint16_t)(filter_knob[0] * 1000.0f), (uint16_t)(filter_knob[1] * 1000.0f));

            /* Touch keys: PLANT (OSC + key), starter pick (LFO + key), or GROW/PLAY! */
            if (mod >= 0) {
                int k = jt_keyboard_lowest(down);
                if (k >= 0) {
                    btn_acted = true;
                    if (mod == BTN_OSC) {
                        /* PLANT branch k as the new central seed! */
                        dna_t next_seed;
                        compute_branch_dna(&next_seed, k);
                        push_undo();
                        copy_dna(&st.seed, &next_seed);
                        if (st.gen < 999) st.gen++;
                        st.growth = 0.35f;
                        st.mut_seed ^= samples ^ ((uint32_t)(k + 1) * 0x45D9F3Bu);
                        xorshift32(&st.mut_seed);
                        rebuild_mutations();

                        char *tp = toast_buf, *te = toast_buf + sizeof toast_buf - 1;
                        tp = append_str(tp, "PLANTED GEN ", te);
                        append_int(tp, st.gen, te);
                        toast_until = ms + 900u;
                        burst_until = ms + 700u;
                        seed_flash_until = ms + 450u;
                        last_branch = -1;

                        jt_irq_off();
                        trigger_voice(-1, scale_note(0), 0.96f, &st.seed, false);
                        jt_irq_on();
                    } else if (mod == BTN_LFO && k < STARTERS) {
                        load_starter(k, true);
                        char *tp = toast_buf, *te = toast_buf + sizeof toast_buf - 1;
                        tp = append_str(tp, "SEED: ", te);
                        append_str(tp, STARTER_NAME[st.starter_idx], te);
                        toast_until = ms + 700u;
                        seed_flash_until = ms + 350u;
                        jt_irq_off();
                        trigger_voice(-1, scale_note(0), 0.92f, &st.seed, false);
                        jt_irq_on();
                    } else if (mod == BTN_ARP && k < ARP_PATS) {
                        st.arp_pat = (uint8_t)k;
                        sync_params();
                    }
                }
            } else {
                /* Main touch keys: audition mutant branches (GROW) or play bred seed (PLAY) */
                for (int k = 0; k < BRANCHES; k++) {
                    uint16_t b = JT_KEYBOARD_BIT(k);
                    if (down & b) {
                        dna_t d;
                        if (st.play_mode) copy_dna(&d, &st.seed);
                        else compute_branch_dna(&d, k);
                        uint8_t note = scale_note(k);
                        jt_irq_off();
                        trigger_voice(k, note, 0.94f, &d, false);
                        jt_irq_on();
                        last_branch = k;
                        last_note = note;
                    }
                    if (up & b) {
                        release_branch(k);
                    }
                }
            }

            if (arp_on && arp_last_branch >= 0) {
                last_branch = arp_last_branch;
                last_note = scale_note(arp_last_branch);
            }

            /* Button lights */
            uint8_t want = 0;
            if (mod >= 0) {
                want = (uint8_t)(1u << mod);
            } else {
                if (voice_flash) { want |= JT_LED_OSC; voice_flash = 0; }
                if (st.growth > 0.65f) want |= JT_LED_LFO;
                if (st.fx_boost) want |= JT_LED_FILTER;
                if (st.play_mode) want |= JT_LED_AMP;
                if (arp_on && !arp_beat_flash) want |= JT_LED_ARP;
                arp_beat_flash = 0;
                if (undo_count > 0) want |= JT_LED_SETTINGS;
            }
            if (want != leds) { leds = want; jt_leds(leds); }

            /* Draw OLED */
            jt_oled_clear();
            if (mod >= 0) {
                int pct = saving ? (int)((ms - save_since) * 100u / SAVE_HOLD_MS) : -1;
                draw_modifier(mod, owns, pct);
            } else {
                const char *toast = (ms < toast_until) ? toast_buf : 0;
                draw_main(ms, stable, last_branch, last_note, ms < seed_flash_until, burst_until, toast);
            }
            jt_oled_flush();
        }
    }
}
