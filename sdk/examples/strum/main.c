/* Strum: a 16-string physical-modeled strumplate, autoharp and MIDI harp.
 *
 * The 16 capacitive touch keys are 16 waveguide strings tuned to the active chord or scale.
 * Swipe a finger across the keys to strum (swipe speed sets velocity), turn SELECT with the
 * other hand to change chords, and tap SELECT to palm-mute.
 *
 *   touch keys         pluck or swipe-strum the 16 strings
 *   SELECT turn        step through the 8-chord wheel (or edit when a button is held)
 *   SELECT tap         palm-mute (choke all ringing strings)
 *   hold SELECT + key  latch or unlatch a sympathetic drone on that string
 *   CUTOFF, RESONANCE  analog filter (body tone and feedback bloom), once moved
 *
 *   OSC      tap: next model (HARP, STEEL, KOTO, CLAV, EBOW, BELL)
 *            hold + key 1..6: pick model | knobs: pick brightness, buzz/ring
 *   LFO      tap: toggle Chord Wheel vs Free Chord
 *            hold + piano keys: set root | SELECT: chord quality | knobs: vibrato rate, depth
 *   FILTER   tap: toggle analog filter envelope tracking
 *            hold + knobs: reverb mix, reverb size | SELECT: drone level
 *   AMP      tap: toggle long sustain vs damped strings
 *            hold + knobs: string decay, velocity sensitivity | SELECT: octave (-1..+1)
 *   ARP      tap: auto-strum on / off
 *            hold + key 1..6: strum pattern | SELECT: tempo | knobs: strum spread, swing
 *   SETTINGS tap: next tuning (CHORD, PENTA, HIRA, LYDIAN, FIFTH, CHROM)
 *            hold + key 1..6: pick tuning | SELECT: USB MIDI out on/off
 *            hold SETTINGS + hold SELECT (1 s): save settings to EEPROM
 *
 * USB MIDI out sends strummed notes with swipe-derived velocity. Holding 2+ notes over USB
 * MIDI (or the JT-4000M MIDI socket) re-tunes all 16 strings to that chord; a single note
 * plays the waveguide directly.
 */
#include "jt4000.h"
#include "jt_dsp.h"

#define SR ((float)JT_SAMPLE_RATE)
#define FX_SR 16000.0f
#define STRINGS 16
#define VOICES 8
#define WAVE_LEN 512                        /* supports down to C2 (65.4 Hz = 489 samples) */
#define WAVE_MASK (WAVE_LEN - 1)
#define STORE_AT 0x0200
#define STORE_TAG JT_TAG('S', 'T', 'R', 'M')
#define SAVE_HOLD_MS 1000

enum { BTN_OSC, BTN_LFO, BTN_FILTER, BTN_AMP, BTN_ARP, BTN_SETTINGS, BTNS };
enum { MOD_HARP, MOD_STEEL, MOD_KOTO, MOD_CLAV, MOD_EBOW, MOD_BELL, MODELS };
enum { TUNE_CHORD, TUNE_PENTA, TUNE_HIRA, TUNE_LYDIAN, TUNE_FIFTH, TUNE_CHROM, TUNINGS };
enum { PAT_DOWN, PAT_UP, PAT_FOLK, PAT_ROLL, PAT_TREM, PAT_WALTZ, PATTERNS };
enum { Q_MAJ, Q_MIN, Q_MAJ7, Q_MIN7, Q_DOM7, Q_SUS2, Q_ADD9, Q_MIN9, QUALITIES };

static const char *const MODEL_NAME[MODELS] = {"HARP", "STEEL", "KOTO", "CLAV", "EBOW", "BELL"};
static const char *const TUNE_NAME[TUNINGS] = {"CHORD", "PENTA", "HIRA", "LYDIAN", "FIFTH", "CHROM"};
static const char *const PAT_NAME[PATTERNS] = {"DOWN", "UP", "FOLK", "ROLL", "TREM", "WALTZ"};
static const char *const NOTE_NAME[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
static const char *const QUAL_NAME[QUALITIES] = {"", "m", "maj7", "m7", "7", "sus2", "add9", "m9"};
static const char *const QUAL_LONG[QUALITIES] = {"MAJOR", "MINOR", "MAJ7", "MIN7", "DOM7", "SUS2", "ADD9", "MIN9"};

/* 4 tones per chord quality (semitones above root) */
static const uint8_t CHORD_TONES[QUALITIES][4] = {
    {0, 4, 7, 12},
    {0, 3, 7, 12},
    {0, 4, 7, 11},
    {0, 3, 7, 10},
    {0, 4, 7, 10},
    {0, 2, 7, 12},
    {0, 4, 7, 14},
    {0, 3, 7, 14},
};

/* 8-chord harmonic wheel relative to key_root */
static const struct { int8_t offset; uint8_t qual; } WHEEL[8] = {
    {0, Q_MAJ7}, {2, Q_MIN7}, {4, Q_MIN7}, {5, Q_MAJ7},
    {7, Q_DOM7}, {9, Q_MIN9}, {5, Q_ADD9}, {7, Q_SUS2},
};

/* Scale tables (semitones above root) */
static const uint8_t PENTA_MAJ[5] = {0, 2, 4, 7, 9};
static const uint8_t PENTA_MIN[5] = {0, 3, 5, 7, 10};
static const uint8_t HIRA_SCALE[5] = {0, 2, 3, 7, 8};
static const uint8_t LYD_SCALE[7] = {0, 2, 4, 6, 7, 9, 11};
static const uint8_t FIFTH_SCALE[4] = {0, 2, 7, 12};

/* Model defaults: {pick_bright, buzz_ring, decay, pick_pos, damp_base} */
static const float MODEL_DEF[MODELS][5] = {
    {0.42f, 0.00f, 0.72f, 0.36f, 0.34f},    /* HARP: warm finger pluck */
    {0.82f, 0.08f, 0.78f, 0.14f, 0.18f},    /* STEEL: bright crisp bridge pick */
    {0.70f, 0.72f, 0.68f, 0.22f, 0.22f},    /* KOTO: asymmetric jawari buzz */
    {0.88f, 0.35f, 0.36f, 0.10f, 0.26f},    /* CLAV: snappy punchy bridge */
    {0.55f, 0.45f, 0.85f, 0.32f, 0.24f},    /* EBOW: continuous bowed sustain */
    {0.76f, 0.78f, 0.76f, 0.26f, 0.16f},    /* BELL: kalimba / struck bar overtone */
};

/* ---- persistent settings (saved to EEPROM via jt_store_save) ---- */
typedef struct {
    uint8_t model, tuning, pattern;
    uint8_t key_root, wheel_idx, free_root, free_qual;
    uint8_t free_chord, env_follow, sustain_open, midi_out;
    int8_t octave;
    uint8_t bpm;
    uint8_t _pad[3];
    float bright, buzz;                     /* OSC knobs */
    float vib_rate, vib_depth;              /* LFO knobs */
    float rev_mix, rev_size;                /* FILTER knobs */
    float decay, vel_sens;                  /* AMP knobs */
    float strum_spread, swing;              /* ARP knobs */
    float drone_level;                      /* FILTER + SELECT */
} cfg_t;

static cfg_t cfg = {
    .model = MOD_HARP,
    .tuning = TUNE_CHORD,
    .pattern = PAT_DOWN,
    .key_root = 0,                          /* C */
    .wheel_idx = 0,                         /* Cmaj7 */
    .free_root = 0,
    .free_qual = Q_MAJ7,
    .free_chord = 0,
    .env_follow = 1,
    .sustain_open = 1,
    .midi_out = 1,
    .octave = 0,
    .bpm = 104,
    .bright = 0.42f,
    .buzz = 0.00f,
    .vib_rate = 0.38f,
    .vib_depth = 0.12f,
    .rev_mix = 0.34f,
    .rev_size = 0.62f,
    .decay = 0.72f,
    .vel_sens = 0.75f,
    .strum_spread = 0.35f,
    .swing = 0.0f,
    .drone_level = 0.55f,
};

/* ---- helpers (no C stdlib) ---- */
static float clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }
static float absf(float x) { return x < 0.0f ? -x : x; }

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

/* ---- physical-modeling waveguide voices ---- */
typedef struct {
    float buf[WAVE_LEN];
    uint16_t w;
    float note;
    float lp_prev;
    float ap_x, ap_y;
    float dc_x, dc_y;
    float pick_lp;
    float bell_ph, bell_inc, bell_amp;
    float bow_ph;
    float excite_gain;
    float pick_cut;
    float energy;
    float damp;
    float fb;
    uint16_t excite_left, excite_total, pick_off;
    uint32_t age;
    int8_t string_idx;                      /* 0..15 for touch string, -1 for direct MIDI */
    uint8_t midi_note;
    uint8_t active;
    uint8_t held;
    uint8_t muted;
    uint8_t model;
} voice_t;

static voice_t voices[VOICES];
static jt_reverb_t reverb;
static jt_lfo_t vib_lfo = {.wave = JT_LFO_SINE};

/* Shared state between main loop and render() */
static volatile uint32_t samples;
static volatile uint32_t audio_blocks;
static volatile uint8_t string_note[STRINGS];
static volatile float string_energy[STRINGS];
static volatile float master_env;
static volatile uint16_t drone_mask;
static volatile uint16_t held_keys;
static volatile uint8_t arp_on;
static volatile uint8_t strum_flash;        /* pulses LED/UI when a string is plucked */
static volatile uint8_t arp_beat_flash;
static volatile uint32_t rng_state = 0x13572468u;
static uint32_t voice_clock;

/* Lock-free MIDI out queue (written in render() for auto-strum, drained in main loop) */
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

static float fast_noise(void) {
    uint32_t x = rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_state = x;
    return (float)(int32_t)x * (1.0f / 2147483648.0f);
}

/* Auto-strum state (runs inside render() on sample count) */
static struct {
    int32_t step_left;
    int32_t strum_gap;
    uint8_t step;
    uint8_t sweep_pos, sweep_end;
    int8_t sweep_dir;
    uint8_t sweep_active;
    uint8_t sweep_vel;
    uint8_t last_midi_note;
} arp;

/* Precomputed block parameters (copied in main loop, read in render) */
static struct {
    float bright, buzz, decay_sec, damp_base, pick_pos;
    float vib_depth, rev_mix, drone_level;
    float step_samples, strum_gap_samples, swing;
    uint8_t model, pattern, sustain_open, midi_out;
} P;

static void sync_params(void) {
    int m = cfg.model;
    P.model = (uint8_t)m;
    P.pattern = cfg.pattern;
    P.sustain_open = cfg.sustain_open;
    P.midi_out = cfg.midi_out;
    P.bright = cfg.bright;
    P.buzz = cfg.buzz;
    P.decay_sec = 0.25f + 4.8f * cfg.decay * cfg.decay;     /* 0.25 s .. 5.05 s */
    P.damp_base = MODEL_DEF[m][4];
    P.pick_pos = MODEL_DEF[m][3];
    P.vib_depth = cfg.vib_depth * cfg.vib_depth * 0.45f;    /* up to 45 cents */
    P.rev_mix = cfg.rev_mix * 0.85f;
    P.drone_level = cfg.drone_level;
    P.swing = cfg.swing * 0.35f;
    P.step_samples = SR * 15.0f / (float)cfg.bpm;           /* 16th note */
    P.strum_gap_samples = SR * (0.008f + 0.042f * cfg.strum_spread);
    reverb.decay = 0.25f + 0.68f * cfg.rev_size;
    reverb.damp = 0.35f;
    jt_lfo_hz(&vib_lfo, 0.6f + 7.5f * cfg.vib_rate, SR / (float)JT_AUDIO_BLOCK);
}

/* External MIDI chord state */
static uint8_t ext_held[16];
static int ext_count;

static int active_root(void) {
    return cfg.free_chord ? cfg.free_root : (cfg.key_root + WHEEL[cfg.wheel_idx].offset) % 12;
}

static int active_qual(void) {
    return cfg.free_chord ? cfg.free_qual : WHEEL[cfg.wheel_idx].qual;
}

static void rebuild_strings(void) {
    uint8_t notes[STRINGS];
    int oct_shift = cfg.octave * 12;

    if (ext_count >= 2) {
        /* Sort held external MIDI notes and spread them across 16 strings */
        uint8_t sorted[16];
        int n = ext_count;
        for (int i = 0; i < n; i++) sorted[i] = ext_held[i];
        for (int i = 1; i < n; i++) {
            uint8_t v = sorted[i];
            int j = i - 1;
            while (j >= 0 && sorted[j] > v) { sorted[j + 1] = sorted[j]; j--; }
            sorted[j + 1] = v;
        }
        int base_oct = (sorted[0] / 12) * 12;
        if (base_oct < 36) base_oct = 36;
        if (base_oct > 60) base_oct = 60;
        for (int s = 0; s < STRINGS; s++) {
            int idx = s % n;
            int oct = s / n;
            int pitch = sorted[idx] + oct * 12 + oct_shift;
            while (pitch < 40) pitch += 12;
            while (pitch > 96) pitch -= 12;
            notes[s] = (uint8_t)pitch;
        }
    } else if (cfg.tuning == TUNE_CHROM) {
        for (int s = 0; s < STRINGS; s++) {
            int p = 47 + s + oct_shift;                     /* B2..D4 */
            if (p < 36) p = 36;
            if (p > 96) p = 96;
            notes[s] = (uint8_t)p;
        }
    } else {
        int root = active_root();
        int qual = active_qual();
        int base = 48 + root + oct_shift;                   /* C3..B3 + octave */
        if (base > 55 + oct_shift) base -= 12;              /* keep lowest strings in warm harp range */
        while (base < 38) base += 12;

        for (int s = 0; s < STRINGS; s++) {
            int pitch = base;
            switch (cfg.tuning) {
            case TUNE_CHORD: {
                int tone = CHORD_TONES[qual][s & 3];
                pitch = base + (s >> 2) * 12 + tone;
                break;
            }
            case TUNE_PENTA: {
                bool is_min = (qual == Q_MIN || qual == Q_MIN7 || qual == Q_MIN9);
                const uint8_t *sc = is_min ? PENTA_MIN : PENTA_MAJ;
                pitch = base + (s / 5) * 12 + sc[s % 5];
                break;
            }
            case TUNE_HIRA:
                pitch = base + (s / 5) * 12 + HIRA_SCALE[s % 5];
                break;
            case TUNE_LYDIAN:
                pitch = base + (s / 7) * 12 + LYD_SCALE[s % 7];
                break;
            case TUNE_FIFTH:
            default:
                pitch = base + (s >> 2) * 12 + FIFTH_SCALE[s & 3];
                break;
            }
            while (pitch > 96) pitch -= 12;
            while (pitch < 38) pitch += 12;
            notes[s] = (uint8_t)pitch;
        }
    }

    jt_irq_off();
    for (int s = 0; s < STRINGS; s++) string_note[s] = notes[s];
    jt_irq_on();
}

/* Clear waveguide buffer without GCC synthesizing a memset call under -nostdlib. */
static void clear_wave(float *buf) {
    volatile float *p = buf;
    for (int i = 0; i < WAVE_LEN; i++) p[i] = 0.0f;
}

/* Pluck a waveguide voice. Call from audio interrupt, or with interrupts off. */
static void pluck_voice(int s_idx, uint8_t midi_note, uint8_t velocity, bool is_drone) {
    /* Re-use an existing voice on the same string if present, else pick quietest / oldest */
    int best = -1;
    if (s_idx >= 0) {
        for (int i = 0; i < VOICES; i++)
            if (voices[i].active && voices[i].string_idx == s_idx) { best = i; break; }
    }
    if (best < 0) {
        float best_score = 1e9f;
        for (int i = 0; i < VOICES; i++) {
            voice_t *v = &voices[i];
            float score;
            if (!v->active) score = -2.0f;
            else if (v->muted) score = -1.0f + v->energy;
            else if (v->string_idx >= 0 && (drone_mask & JT_KEYBOARD_BIT(v->string_idx)))
                score = 10.0f + v->energy;                  /* protect latched drones */
            else score = v->energy + (float)(v->age & 0xFFFFu) * 1e-6f;
            if (score < best_score) { best_score = score; best = i; }
        }
    }

    voice_t *v = &voices[best];
    float vel = (float)velocity * (1.0f / 127.0f);
    vel = clampf((1.0f - cfg.vel_sens) * 0.78f + cfg.vel_sens * vel, 0.22f, 1.0f);

    float hz = jt_note_hz((float)midi_note);
    float period = clampf(SR / hz, 6.0f, (float)(WAVE_LEN - 4));

    /* If re-plucking a different note or inactive voice, clear delay line cleanly */
    if (!v->active || v->midi_note != midi_note) {
        clear_wave(v->buf);
        v->lp_prev = v->ap_x = v->ap_y = v->dc_x = v->dc_y = 0.0f;
        v->pick_lp = 0.0f;
        v->w = 0;
        v->bow_ph = 0.0f;
    }

    v->note = (float)midi_note;
    v->midi_note = midi_note;
    v->string_idx = (int8_t)s_idx;
    v->active = 1;
    v->held = is_drone ? 1 : (s_idx >= 0 ? 1 : 1);
    v->muted = 0;
    v->model = P.model;
    v->age = ++voice_clock;

    int total = (int)(period * (P.model == MOD_CLAV ? 0.85f : 1.05f));
    if (total < 24) total = 24;
    if (total > WAVE_LEN - 8) total = WAVE_LEN - 8;
    v->excite_total = (uint16_t)total;
    v->excite_left = (uint16_t)(P.model == MOD_EBOW ? total / 2 : total);

    int poff = (int)(period * P.pick_pos);
    if (poff < 2) poff = 2;
    if (poff >= WAVE_LEN - 4) poff = WAVE_LEN - 4;
    v->pick_off = (uint16_t)poff;

    /* Brightness lowpass for pick excitation: scales with velocity and model */
    float br = clampf(P.bright * (0.45f + 0.65f * vel), 0.08f, 0.98f);
    v->pick_cut = 0.06f + 0.88f * br * br;
    v->excite_gain = (is_drone ? 0.45f * P.drone_level : 1.0f) * (0.45f + 0.60f * vel);
    if (P.model == MOD_EBOW) v->excite_gain *= 0.35f;

    /* Bell / Kalimba metallic attack bar overtone (ratio 2.756 = ideal free-free bar) */
    if (P.model == MOD_BELL) {
        v->bell_ph = 0.0f;
        v->bell_inc = hz * 2.756f / SR;
        if (v->bell_inc > 0.45f) v->bell_inc = 0.45f;
        v->bell_amp = 0.24f * vel * (0.3f + 0.7f * P.buzz);
    } else {
        v->bell_amp = 0.0f;
    }

    if (v->energy < vel * 0.75f) v->energy = vel * 0.75f;
    if (s_idx >= 0 && s_idx < STRINGS) {
        if (string_energy[s_idx] < vel) string_energy[s_idx] = vel;
    }
    strum_flash = 1;
}

static void palm_mute_all(void) {
    jt_irq_off();
    for (int i = 0; i < VOICES; i++) {
        if (voices[i].active) {
            voices[i].muted = 1;
            voices[i].held = 0;
            voices[i].excite_left = 0;
        }
    }
    drone_mask = 0;
    jt_irq_on();
}

static void release_string(int s_idx) {
    jt_irq_off();
    for (int i = 0; i < VOICES; i++) {
        if (voices[i].active && voices[i].string_idx == s_idx) {
            voices[i].held = 0;
            if (!P.sustain_open && voices[i].model != MOD_EBOW && !(drone_mask & JT_KEYBOARD_BIT(s_idx)))
                voices[i].muted = 1;
        }
    }
    jt_irq_on();
}

/* ---- auto-strum sequencer (runs in render() on sample clock) ---- */
static void arp_trigger_step(void) {
    int s = arp.step;
    arp.step = (uint8_t)((s + 1) % (P.pattern == PAT_WALTZ ? 12 : 16));
    if ((s & 3) == 0) arp_beat_flash = 1;

    switch (P.pattern) {
    case PAT_DOWN:
        if ((s & 3) == 0) {
            arp.sweep_pos = 0; arp.sweep_end = 15; arp.sweep_dir = 1;
            arp.sweep_active = 1; arp.sweep_vel = (s == 0) ? 116 : 96;
            arp.strum_gap = 0;
        }
        break;
    case PAT_UP:
        if ((s & 3) == 0) {
            arp.sweep_pos = 15; arp.sweep_end = 0; arp.sweep_dir = -1;
            arp.sweep_active = 1; arp.sweep_vel = (s == 0) ? 112 : 94;
            arp.strum_gap = 0;
        }
        break;
    case PAT_FOLK:
        /* Guitar strum pattern: D . . . D . U . . . U . D . U . */
        if (s == 0) {
            arp.sweep_pos = 0; arp.sweep_end = 11; arp.sweep_dir = 1;
            arp.sweep_active = 1; arp.sweep_vel = 116; arp.strum_gap = 0;
        } else if (s == 4 || s == 12) {
            arp.sweep_pos = 2; arp.sweep_end = 13; arp.sweep_dir = 1;
            arp.sweep_active = 1; arp.sweep_vel = 102; arp.strum_gap = 0;
        } else if (s == 6 || s == 10 || s == 14) {
            arp.sweep_pos = 14; arp.sweep_end = 6; arp.sweep_dir = -1;
            arp.sweep_active = 1; arp.sweep_vel = 86; arp.strum_gap = 0;
        }
        break;
    case PAT_ROLL: {
        static const uint8_t ROLL_SEQ[16] = {0, 3, 5, 7, 8, 11, 13, 15, 14, 12, 10, 8, 6, 4, 2, 1};
        int k = ROLL_SEQ[s & 15];
        uint8_t n = string_note[k];
        pluck_voice(k, n, (s & 3) == 0 ? 110 : 84, false);
        if (P.midi_out) {
            if (arp.last_midi_note) queue_midi(0x80, arp.last_midi_note, 0);
            queue_midi(0x90, n, (s & 3) == 0 ? 110 : 84);
            arp.last_midi_note = n;
        }
        break;
    }
    case PAT_TREM: {
        static const uint8_t TREM_SEQ[8] = {4, 7, 8, 11, 12, 11, 8, 7};
        int k = TREM_SEQ[(s >> 1) & 7] + (s & 1 ? 0 : 0);
        uint8_t n = string_note[k];
        pluck_voice(k, n, (s & 1) ? 76 : 104, false);
        if (P.midi_out) {
            if (arp.last_midi_note) queue_midi(0x80, arp.last_midi_note, 0);
            queue_midi(0x90, n, (s & 1) ? 76 : 104);
            arp.last_midi_note = n;
        }
        break;
    }
    case PAT_WALTZ:
        /* 3/4 waltz: bass root on 0, chord sweeps on 4 and 8 */
        if (s == 0) {
            uint8_t n = string_note[0];
            pluck_voice(0, n, 118, false);
            if (P.midi_out) {
                if (arp.last_midi_note) queue_midi(0x80, arp.last_midi_note, 0);
                queue_midi(0x90, n, 118);
                arp.last_midi_note = n;
            }
        } else if (s == 4 || s == 8) {
            arp.sweep_pos = (s == 4) ? 4 : 6;
            arp.sweep_end = (s == 4) ? 11 : 14;
            arp.sweep_dir = 1;
            arp.sweep_active = 1;
            arp.sweep_vel = (s == 4) ? 94 : 84;
            arp.strum_gap = 0;
        }
        break;
    default:
        break;
    }
}

/* ---- audio render interrupt (64 samples = 2 ms) ---- */
static void render(int16_t *out, int n) {
    static float wet_now, wet_prev, half_in;
    static int alt;
    static uint32_t drone_tick;

    audio_blocks++;

    /* Block-rate updates: vibrato, per-voice pitch & decay coefficients */
    float vib = jt_lfo_next(&vib_lfo) * P.vib_depth;
    float damp_global = clampf(P.damp_base * (1.25f - 0.65f * P.bright), 0.04f, 0.48f);
    float buzz_amt = (P.model == MOD_KOTO) ? (0.15f + 1.15f * P.buzz) :
                     (P.model == MOD_CLAV) ? (0.25f * P.buzz) : 0.0f;

    /* Per-block voice coefficient setup */
    float v_ap_c[VOICES];
    int v_delay_i[VOICES];
    for (int i = 0; i < VOICES; i++) {
        voice_t *v = &voices[i];
        if (!v->active) continue;
        float hz = jt_note_hz(v->note + vib);
        float period = clampf(SR / hz, 6.0f, (float)(WAVE_LEN - 4));
        float dm = damp_global;
        if (v->muted) dm = 0.45f;
        v->damp = dm;

        /* Exact delay = period - dm (2-point FIR lowpass delay = dm samples) */
        float d = period - dm;
        if (d < 3.0f) d = 3.0f;
        int ni = (int)(d - 0.5f);
        if (ni < 2) ni = 2;
        if (ni > WAVE_LEN - 3) ni = WAVE_LEN - 3;
        float frac = d - (float)ni;                 /* in [0.5, 1.5] */
        v_delay_i[i] = ni;
        v_ap_c[i] = (1.0f - frac) / (1.0f + frac);  /* Thiran 1st-order allpass */

        if (v->muted) {
            /* Smooth ~35 ms choke without clicking */
            v->fb = jt_exp2(-10.0f / (0.045f * hz));
            if (v->fb < 0.65f) v->fb = 0.65f;
        } else {
            float t60 = P.decay_sec;
            if (v->model == MOD_CLAV) t60 *= 0.42f;
            else if (v->model == MOD_EBOW && v->held) t60 *= 2.5f;
            else if (!P.sustain_open && !v->held) t60 *= 0.25f;
            float g = jt_exp2(-10.0f / (t60 * hz));
            v->fb = clampf(g, 0.72f, 0.9993f);
        }
    }

    /* Gentle periodic drone shimmer if any strings are latched */
    uint16_t dm_mask = drone_mask;
    if (dm_mask && ++drone_tick >= 125) {           /* every 250 ms */
        drone_tick = 0;
        for (int s = 0; s < STRINGS; s++) {
            if (!(dm_mask & JT_KEYBOARD_BIT(s))) continue;
            /* Gently sustain if energy dipped below drone target */
            if (string_energy[s] < 0.28f * P.drone_level) {
                pluck_voice(s, string_note[s], (uint8_t)(48 + (int)(50.0f * P.drone_level)), true);
                break;
            }
        }
    }

    float block_peak = 0.0f;

    for (int i = 0; i < n; i++) {
        samples++;

        /* Auto-strum clock */
        if (arp_on) {
            if (--arp.step_left <= 0) {
                float len = P.step_samples * ((arp.step & 1) ? (1.0f - P.swing) : (1.0f + P.swing));
                arp.step_left += (int32_t)len;
                if (arp.step_left < 64) arp.step_left = 64;
                arp_trigger_step();
            }
            if (arp.sweep_active && --arp.strum_gap <= 0) {
                int k = arp.sweep_pos;
                uint8_t mn = string_note[k];
                pluck_voice(k, mn, arp.sweep_vel, false);
                if (P.midi_out) {
                    if (arp.last_midi_note) queue_midi(0x80, arp.last_midi_note, 0);
                    queue_midi(0x90, mn, arp.sweep_vel);
                    arp.last_midi_note = mn;
                }
                if (arp.sweep_pos == arp.sweep_end) {
                    arp.sweep_active = 0;
                } else {
                    arp.sweep_pos = (uint8_t)((int)arp.sweep_pos + arp.sweep_dir);
                    arp.strum_gap = (int32_t)P.strum_gap_samples;
                    if (arp.strum_gap < 16) arp.strum_gap = 16;
                }
            }
        }

        float mix = 0.0f;
        for (int v_i = 0; v_i < VOICES; v_i++) {
            voice_t *v = &voices[v_i];
            if (!v->active) continue;

            uint16_t w = v->w;
            /* Read integer delay tap */
            float x = v->buf[(w - (uint16_t)v_delay_i[v_i]) & WAVE_MASK];

            /* Thiran 1st-order allpass fractional delay */
            float ap = v_ap_c[v_i] * x + v->ap_x - v_ap_c[v_i] * v->ap_y;
            v->ap_x = x;
            v->ap_y = ap;

            /* 2-point FIR lowpass string damping */
            float lp = (1.0f - v->damp) * ap + v->damp * v->lp_prev;
            v->lp_prev = ap;

            /* Asymmetric bridge buzz (strictly contractive: |out| <= |in|, cannot blow up) */
            float s = lp * v->fb;
            if (buzz_amt > 0.01f && s > 0.0f) s = s / (1.0f + buzz_amt * s);

            /* Pluck excitation burst (shaped noise with pick-position comb) */
            if (v->excite_left > 0) {
                float nz = fast_noise();
                v->pick_lp += (nz - v->pick_lp) * v->pick_cut;
                float prog = (float)v->excite_left / (float)v->excite_total;
                float win = prog * (1.0f - prog) * 4.0f;     /* smooth arch 0..1..0 */
                float comb = v->buf[(w - v->pick_off) & WAVE_MASK];
                s += (v->pick_lp - 0.55f * comb) * win * v->excite_gain;
                v->excite_left--;
            }

            /* Continuous E-Bow excitation while string is held */
            if (v->model == MOD_EBOW && v->held && !v->muted) {
                float target = 0.72f + 0.35f * P.buzz;
                if (v->energy < target) {
                    float drive = (target - v->energy) * 0.11f;
                    v->bow_ph += jt_note_hz(v->note) / SR;
                    if (v->bow_ph >= 1.0f) v->bow_ph -= 1.0f;
                    float exc = fast_noise() * 0.25f + jt_sin(v->bow_ph) * 0.75f;
                    s += exc * drive;
                }
            }

            /* Soft safety clamp inside waveguide */
            if (s > 1.5f) s = 1.5f;
            else if (s < -1.5f) s = -1.5f;

            v->buf[w] = s;
            v->w = (uint16_t)((w + 1u) & WAVE_MASK);

            /* DC blocker outside the waveguide loop so loop pitch stays exact */
            float y = s - v->dc_x + 0.995f * v->dc_y;
            v->dc_x = s;
            v->dc_y = y;

            /* Optional Kalimba / Bell metallic bar overtone */
            if (v->bell_amp > 0.0005f) {
                v->bell_ph += v->bell_inc;
                if (v->bell_ph >= 1.0f) v->bell_ph -= 1.0f;
                y += jt_sin(v->bell_ph) * v->bell_amp;
                v->bell_amp *= 0.99945f;
            }

            /* Per-voice energy tracker (for OLED string animation + auto-sleep) */
            float ay = absf(y);
            if (ay > v->energy) v->energy += (ay - v->energy) * 0.15f;
            else v->energy *= 0.99945f;

            if (v->excite_left == 0 && v->energy < 0.0004f && !(v->model == MOD_EBOW && v->held)) {
                v->active = 0;
                v->energy = 0.0f;
            }

            mix += y;
        }

        float dry = mix * 0.56f;

        /* 16 kHz reverb (every second sample) */
        float y;
        if (alt ^= 1) {
            half_in = dry;
            y = dry + 0.5f * (wet_prev + wet_now) * P.rev_mix;
        } else {
            wet_prev = wet_now;
            wet_now = jt_reverb_next(&reverb, 0.5f * (half_in + dry));
            y = dry + wet_prev * P.rev_mix;
        }

        y = jt_softclip(y * 1.15f);
        float ay = absf(y);
        if (ay > block_peak) block_peak = ay;
        out[i] = (int16_t)(y * 29500.0f);
    }

    /* Update master envelope and per-string visual energy once per block */
    if (block_peak > master_env) master_env += (block_peak - master_env) * 0.25f;
    else master_env *= 0.94f;

    for (int s = 0; s < STRINGS; s++) {
        float best_e = 0.0f;
        for (int i = 0; i < VOICES; i++)
            if (voices[i].active && voices[i].string_idx == s && voices[i].energy > best_e)
                best_e = voices[i].energy;
        if (best_e > string_energy[s]) string_energy[s] = best_e;
        else string_energy[s] *= 0.92f;
        if (string_energy[s] < 0.003f) string_energy[s] = 0.0f;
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
        /* Hollow indicator before knob takeover: vertical cursor at current value */
        int cx = x + 2 + fill;
        if (cx > x + w - 3) cx = x + w - 3;
        jt_oled_line(cx, y + 1, cx, y + h - 2, true);
        if (fill > 2) jt_oled_line(x + 2, y + h / 2, cx, y + h / 2, true);
    }
}

/* Mini JT-4000 piano: 10 white keys (0,1,3,5,6,8,10,12,13,15), 6 black keys on the joins */
static void draw_piano(int y, int lit_note_pc) {
    static const uint8_t WK[10] = {0, 1, 3, 5, 6, 8, 10, 12, 13, 15};
    static const int8_t BK_AFTER[6] = {1, 2, 4, 5, 6, 8};       /* white-key join index */
    static const uint8_t BK[6] = {2, 4, 7, 9, 11, 14};
    int x0 = 4, kw = 12, kh = 14;
    for (int i = 0; i < 10; i++) {
        int x = x0 + i * kw;
        int pc = (11 + WK[i]) % 12;                             /* key 0 is B (11), key 1 is C (0) */
        bool on = (pc == lit_note_pc);
        rect_frame(x, y, kw + 1, kh);
        if (on) rect_fill(x + 2, y + 8, kw - 3, kh - 10, true);
    }
    for (int i = 0; i < 6; i++) {
        int x = x0 + (BK_AFTER[i] + 1) * kw - 4;
        int pc = (11 + BK[i]) % 12;
        bool on = (pc == lit_note_pc);
        rect_fill(x, y, 8, 8, false);
        rect_frame(x, y, 8, 8);
        if (on) {
            rect_fill(x + 1, y + 1, 6, 6, true);
        } else {
            for (int py = y + 1; py < y + 7; py++)
                for (int px = x + 1; px < x + 7; px++)
                    if (((px + py) & 1) == 0) jt_oled_pixel(px, py, true);
        }
    }
}

static void format_chord(char *buf, int n) {
    char *p = buf, *end = buf + n - 1;
    if (ext_count >= 2) {
        append_str(p, "MIDI", end);
        return;
    }
    if (cfg.tuning == TUNE_CHROM) {
        p = append_str(p, "CHROM", end);
        return;
    }
    int root = active_root();
    int qual = active_qual();
    p = append_str(p, NOTE_NAME[root], end);
    if (cfg.tuning == TUNE_CHORD) {
        append_str(p, QUAL_NAME[qual], end);
    } else {
        p = append_str(p, " ", end);
        append_str(p, TUNE_NAME[cfg.tuning], end);
    }
}

static void draw_play(uint32_t ms, uint16_t stable, int last_dir, bool mute_flash, const char *toast) {
    char title[18];

    /* Top bar: chord/scale on left, model in middle, status on right */
    if (mute_flash) {
        jt_oled_text(0, 0, "PALM MUTE");
    } else if (toast) {
        jt_oled_text(0, 0, toast);
    } else {
        format_chord(title, sizeof title);
        jt_oled_text(0, 0, title);
        jt_oled_text(60, 0, MODEL_NAME[cfg.model]);
        if (arp_on) jt_oled_text(104, 0, "ARP");
        else if (drone_mask) jt_oled_text(104, 0, "DRN");
        else if (last_dir > 0) jt_oled_text(112, 0, ">>");
        else if (last_dir < 0) jt_oled_text(112, 0, "<<");
    }

    /* Nut / bridge divider line */
    jt_oled_line(0, 9, 127, 9, true);

    /* 16 vertical vibrating strings aligned with the 16 touch keys */
    uint32_t anim_ms = ms % 10000u;
    for (int s = 0; s < STRINGS; s++) {
        int cx = 4 + s * 8;
        float e = string_energy[s];
        bool is_held = (stable & JT_KEYBOARD_BIT(s)) != 0;
        bool is_drone = (drone_mask & JT_KEYBOARD_BIT(s)) != 0;

        /* Top nut & bottom bridge anchors */
        jt_oled_pixel(cx, 10, true);
        jt_oled_pixel(cx, 31, true);
        if (is_drone) {
            jt_oled_pixel(cx - 1, 30, true);
            jt_oled_pixel(cx + 1, 30, true);
            jt_oled_pixel(cx, 29, true);
        }

        if (e < 0.015f) {
            jt_oled_line(cx, 11, cx, 30, true);
        } else {
            /* Standing wave vibration along the 20-pixel string span (y = 11..30) */
            float amp = clampf(e * 4.5f, 0.5f, 3.2f);
            float ph = (float)anim_ms * (0.017f + 0.0013f * (float)s) + (float)s * 0.17f;
            ph -= (float)(int)ph;                            /* jt_sin requires 0..1 */
            float osc = jt_sin(ph);
            int prev_x = cx;
            for (int y = 11; y <= 30; y++) {
                float u = (float)(y - 10) * (1.0f / 21.0f);  /* 0..1 along string */
                float env = jt_sin(u * 0.5f);                /* half-sine standing wave */
                int dx = (int)(amp * env * osc + (osc >= 0.0f ? 0.5f : -0.5f));
                int px = cx + dx;
                if (px < 0) px = 0;
                if (px > 127) px = 127;
                jt_oled_pixel(px, y, true);
                if (y > 11 && (px - prev_x > 1 || prev_x - px > 1))
                    jt_oled_pixel((px + prev_x) / 2, y, true);
                prev_x = px;
            }
        }

        /* Finger fret marker when key is touched */
        if (is_held) rect_fill(cx - 1, 19, 3, 3, true);
    }
}

static void draw_modifier(int mod, const int owns[2], int save_pct) {
    char line[20], *p, *end = line + sizeof line - 1;

    if (save_pct >= 0) {
        jt_oled_text(0, 0, "SAVE TO EEPROM");
        draw_bar(0, 14, 128, 10, (float)save_pct * 0.01f, true);
        jt_oled_text(0, 25, "HOLD TO CONFIRM");
        return;
    }

    switch (mod) {
    case BTN_OSC:
        p = append_str(line, "MODEL ", end);
        append_str(p, MODEL_NAME[cfg.model], end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 10, "BRITE");
        draw_bar(48, 10, 80, 7, cfg.bright, owns[0] != 0);
        jt_oled_text(0, 20, cfg.model == MOD_BELL ? "RING" : cfg.model == MOD_EBOW ? "SWELL" : "BUZZ");
        draw_bar(48, 20, 80, 7, cfg.buzz, owns[1] != 0);
        break;
    case BTN_LFO: {
        int r = active_root(), q = active_qual();
        p = append_str(line, NOTE_NAME[r], end);
        p = append_str(p, " ", end);
        append_str(p, QUAL_LONG[q], end);
        jt_oled_text(0, 0, line);
        jt_oled_text(88, 0, cfg.free_chord ? "FREE" : "WHEL");
        jt_oled_text(0, 9, "VIB");
        draw_bar(30, 9, 44, 6, cfg.vib_rate, owns[0] != 0);
        draw_bar(78, 9, 48, 6, cfg.vib_depth, owns[1] != 0);
        draw_piano(17, r);
        break;
    }
    case BTN_FILTER:
        p = append_str(line, "SPACE  DRN ", end);
        append_int(p, (int)(cfg.drone_level * 100.0f + 0.5f), end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 10, "MIX");
        draw_bar(42, 10, 86, 7, cfg.rev_mix, owns[0] != 0);
        jt_oled_text(0, 20, "SIZE");
        draw_bar(42, 20, 86, 7, cfg.rev_size, owns[1] != 0);
        break;
    case BTN_AMP:
        p = append_str(line, "STRINGS OCT ", end);
        if (cfg.octave > 0) p = append_str(p, "+", end);
        append_int(p, cfg.octave, end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 10, "DECAY");
        draw_bar(48, 10, 80, 7, cfg.decay, owns[0] != 0);
        jt_oled_text(0, 20, "VEL");
        draw_bar(48, 20, 80, 7, cfg.vel_sens, owns[1] != 0);
        break;
    case BTN_ARP:
        p = append_str(line, "ARP ", end);
        p = append_str(p, PAT_NAME[cfg.pattern], end);
        p = append_str(p, " ", end);
        append_int(p, cfg.bpm, end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 10, "SPREAD");
        draw_bar(54, 10, 74, 7, cfg.strum_spread, owns[0] != 0);
        jt_oled_text(0, 20, "SWING");
        draw_bar(54, 20, 74, 7, cfg.swing, owns[1] != 0);
        break;
    default:
        p = append_str(line, "TUNE ", end);
        append_str(p, TUNE_NAME[cfg.tuning], end);
        jt_oled_text(0, 0, line);
        p = append_str(line, "MIDI OUT: ", end);
        append_str(p, cfg.midi_out ? "ON" : "OFF", end);
        jt_oled_text(0, 12, line);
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

/* Per-key debouncer: 2 consecutive hits to press, 3 empty reads to release.
 * Lets a sliding finger strum smoothly across adjacent keys without dropping triggers. */
static uint16_t debounce_keys(uint16_t raw) {
    static uint16_t stable;
    static uint8_t cnt[STRINGS];
    for (int k = 0; k < STRINGS; k++) {
        uint16_t b = JT_KEYBOARD_BIT(k);
        bool on = (raw & b) != 0, was = (stable & b) != 0;
        if (on == was) cnt[k] = 0;
        else if (++cnt[k] >= (on ? 2 : 3)) { stable ^= b; cnt[k] = 0; }
    }
    return stable;
}

static void apply_model_defaults(int m) {
    cfg.model = (uint8_t)m;
    cfg.bright = MODEL_DEF[m][0];
    cfg.buzz = MODEL_DEF[m][1];
    cfg.decay = MODEL_DEF[m][2];
    sync_params();
}

int main(void) {
    uint8_t btn_held = 0, leds = 0xFF, ev[4];
    uint16_t touched = 0;
    static uint8_t key_midi_note[STRINGS];  /* exact note sent on note-on, for clean note-off */
    int32_t enc_last;
    int anchor[2], owns[2] = {0, 0};
    float filter_knob[2] = {0.92f, 0.04f};  /* bright open body until knobs move */
    int last_mod = -1;
    int active_btn = -1;
    uint32_t btn_down_ms = 0;
    bool btn_acted = false;
    bool sel_down = false, sel_acted = false;
    uint32_t sel_down_ms = 0;
    bool saving = false;
    uint32_t save_since = 0;
    uint32_t polled = 0;
    uint32_t last_strum_sample = 0;
    int last_strum_key = -10, last_dir = 0;
    uint32_t mute_until = 0, toast_until = 0;
    static char toast_buf[18];
    bool seeded = false;

    jt_init();
    jt_store_load(STORE_AT, STORE_TAG, &cfg, sizeof cfg);
    /* Sanity-clamp loaded config */
    if (cfg.model >= MODELS) cfg.model = MOD_HARP;
    if (cfg.tuning >= TUNINGS) cfg.tuning = TUNE_CHORD;
    if (cfg.pattern >= PATTERNS) cfg.pattern = PAT_DOWN;
    if (cfg.key_root >= 12) cfg.key_root = 0;
    if (cfg.wheel_idx >= 8) cfg.wheel_idx = 0;
    if (cfg.free_root >= 12) cfg.free_root = 0;
    if (cfg.free_qual >= QUALITIES) cfg.free_qual = Q_MAJ7;
    if (cfg.bpm < 60 || cfg.bpm > 180) cfg.bpm = 104;
    if (cfg.octave < -1 || cfg.octave > 1) cfg.octave = 0;

    sync_params();
    rebuild_strings();
    jt_filter(920, 40);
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

        /* Drain outgoing MIDI events queued by auto-strum */
        while (midi_q_r != midi_q_w) {
            uint8_t r = midi_q_r;
            jt_midi_send(midi_q[r].status, midi_q[r].d1, midi_q[r].d2);
            midi_q_r = (uint8_t)((r + 1u) & (MIDI_Q_LEN - 1u));
        }

        /* Incoming MIDI (USB or JT-4000M DIN socket) */
        while (jt_midi_get(ev)) {
            int kind = ev[0] & 0x0F;
            uint8_t note = ev[2], vel = ev[3];
            if (kind == 9 && vel > 0) {
                bool found = false;
                for (int i = 0; i < ext_count; i++) if (ext_held[i] == note) found = true;
                if (!found && ext_count < 16) ext_held[ext_count++] = note;
                if (ext_count >= 2) {
                    rebuild_strings();
                } else {
                    jt_irq_off();
                    pluck_voice(-1, note, vel, false);
                    jt_irq_on();
                }
            } else if (kind == 8 || (kind == 9 && vel == 0)) {
                for (int i = 0; i < ext_count; i++) {
                    if (ext_held[i] == note) {
                        ext_held[i] = ext_held[--ext_count];
                        break;
                    }
                }
                jt_irq_off();
                for (int i = 0; i < VOICES; i++)
                    if (voices[i].active && voices[i].string_idx < 0 && voices[i].midi_note == note)
                        voices[i].held = 0;
                jt_irq_on();
                rebuild_strings();
            } else if (kind == 0xB) {
                /* CC 74 = cutoff, CC 71 = resonance, CC 123 = all notes off */
                if (ev[2] == 74) filter_knob[0] = (float)ev[3] * (1.0f / 127.0f);
                else if (ev[2] == 71) filter_knob[1] = (float)ev[3] * (1.0f / 127.0f);
                else if (ev[2] == 123) palm_mute_all();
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
            held_keys = stable;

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
                            /* Quick tap actions */
                            char *tp = toast_buf, *te = toast_buf + sizeof toast_buf - 1;
                            switch (b) {
                            case BTN_OSC:
                                apply_model_defaults((cfg.model + 1) % MODELS);
                                tp = append_str(tp, "MODEL: ", te);
                                append_str(tp, MODEL_NAME[cfg.model], te);
                                break;
                            case BTN_LFO:
                                cfg.free_chord = !cfg.free_chord;
                                rebuild_strings();
                                append_str(tp, cfg.free_chord ? "FREE CHORD" : "CHORD WHEEL", te);
                                break;
                            case BTN_FILTER:
                                cfg.env_follow = !cfg.env_follow;
                                append_str(tp, cfg.env_follow ? "FILT ENV ON" : "FILT ENV OFF", te);
                                break;
                            case BTN_AMP:
                                cfg.sustain_open = !cfg.sustain_open;
                                sync_params();
                                append_str(tp, cfg.sustain_open ? "SUSTAIN OPEN" : "STRING DAMP", te);
                                break;
                            case BTN_ARP:
                                arp_on = !arp_on;
                                if (arp_on) {
                                    jt_irq_off();
                                    arp.step = 0; arp.step_left = 0; arp.sweep_active = 0;
                                    jt_irq_on();
                                } else if (arp.last_midi_note) {
                                    jt_midi_send(0x80, arp.last_midi_note, 0);
                                    arp.last_midi_note = 0;
                                }
                                tp = append_str(tp, arp_on ? "ARP: " : "ARP OFF", te);
                                if (arp_on) append_str(tp, PAT_NAME[cfg.pattern], te);
                                break;
                            case BTN_SETTINGS:
                                cfg.tuning = (uint8_t)((cfg.tuning + 1) % TUNINGS);
                                rebuild_strings();
                                tp = append_str(tp, "TUNE: ", te);
                                append_str(tp, TUNE_NAME[cfg.tuning], te);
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

            /* SELECT press: tap = palm mute; hold + key = drone; SETTINGS + hold SELECT = save */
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
                    palm_mute_all();
                    mute_until = ms + 450u;
                }
                sel_down = false;
                saving = false;
            }

            /* 1-second save countdown */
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
                    if (cfg.free_chord) {
                        cfg.free_root = (uint8_t)(((int)cfg.free_root + steps % 12 + 12) % 12);
                    } else {
                        cfg.wheel_idx = (uint8_t)(((int)cfg.wheel_idx + steps % 8 + 8) % 8);
                    }
                    rebuild_strings();
                } else {
                    btn_acted = true;
                    switch (mod) {
                    case BTN_OSC:
                        apply_model_defaults(((int)cfg.model + steps % MODELS + MODELS) % MODELS);
                        break;
                    case BTN_LFO:
                        cfg.free_chord = 1;
                        cfg.free_qual = (uint8_t)(((int)cfg.free_qual + steps % QUALITIES + QUALITIES) % QUALITIES);
                        rebuild_strings();
                        break;
                    case BTN_FILTER:
                        cfg.drone_level = clampf(cfg.drone_level + 0.05f * (float)steps, 0.0f, 1.0f);
                        sync_params();
                        break;
                    case BTN_AMP: {
                        int oct = cfg.octave + steps;
                        cfg.octave = (int8_t)(oct < -1 ? -1 : oct > 1 ? 1 : oct);
                        rebuild_strings();
                        break;
                    }
                    case BTN_ARP: {
                        int bpm = (int)cfg.bpm + steps * 2;
                        cfg.bpm = (uint8_t)(bpm < 60 ? 60 : bpm > 180 ? 180 : bpm);
                        sync_params();
                        break;
                    }
                    case BTN_SETTINGS:
                        cfg.midi_out = !cfg.midi_out;
                        sync_params();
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
                    case BTN_OSC:    if (i == 0) cfg.bright = v; else cfg.buzz = v; break;
                    case BTN_LFO:    if (i == 0) cfg.vib_rate = v; else cfg.vib_depth = v; break;
                    case BTN_FILTER: if (i == 0) cfg.rev_mix = v; else cfg.rev_size = v; break;
                    case BTN_AMP:    if (i == 0) cfg.decay = v; else cfg.vel_sens = v; break;
                    case BTN_ARP:    if (i == 0) cfg.strum_spread = v; else cfg.swing = v; break;
                    default:         params_dirty = false; break;
                    }
                }
            }
            if (params_dirty) sync_params();

            /* Analog filter: base cutoff + optional envelope tracking, full resonance range */
            float cut = filter_knob[0];
            if (cfg.env_follow) cut = clampf(cut * 0.72f + 0.35f * master_env + 0.12f, 0.0f, 1.0f);
            jt_filter((uint16_t)(cut * 1000.0f), (uint16_t)(filter_knob[1] * 1000.0f));

            /* Touch keys: modifier selection, drone latch, or live strumming! */
            if (mod >= 0) {
                int k = jt_keyboard_lowest(down);
                if (k >= 0) {
                    btn_acted = true;
                    if (mod == BTN_OSC && k < MODELS) {
                        apply_model_defaults(k);
                    } else if (mod == BTN_LFO) {
                        /* Piano layout: key 0 = B (11), key 1 = C (0), ... */
                        int pc = (11 + k) % 12;
                        if (cfg.free_chord) cfg.free_root = (uint8_t)pc;
                        else cfg.key_root = (uint8_t)pc;
                        rebuild_strings();
                    } else if (mod == BTN_ARP && k < PATTERNS) {
                        cfg.pattern = (uint8_t)k;
                        sync_params();
                    } else if (mod == BTN_SETTINGS && k < TUNINGS) {
                        cfg.tuning = (uint8_t)k;
                        rebuild_strings();
                    }
                }
            } else if (sel_down && down) {
                /* Hold SELECT + touch key: latch/unlatch sympathetic drone string */
                for (int k = 0; k < STRINGS; k++) {
                    uint16_t b = JT_KEYBOARD_BIT(k);
                    if (!(down & b)) continue;
                    sel_acted = true;
                    jt_irq_off();
                    drone_mask ^= b;
                    if (drone_mask & b) pluck_voice(k, string_note[k], 96, true);
                    jt_irq_on();
                }
            } else {
                /* Live strumming & plucking */
                for (int k = 0; k < STRINGS; k++) {
                    uint16_t b = JT_KEYBOARD_BIT(k);
                    if (down & b) {
                        uint8_t vel = 98;
                        uint32_t dt_samp = samples - last_strum_sample;
                        int dk = k - last_strum_key;
                        if (last_strum_key >= 0 && dk != 0 && dk >= -2 && dk <= 2 && dt_samp < 8000u) {
                            /* Derive swipe velocity from time between adjacent keys (16..250 ms) */
                            float dt_ms = (float)dt_samp * (1.0f / 32.0f);
                            float fast = clampf((180.0f - dt_ms) * (1.0f / 160.0f), 0.0f, 1.0f);
                            vel = (uint8_t)(58 + (int)(69.0f * fast));
                            last_dir = dk > 0 ? 1 : -1;
                        } else {
                            last_dir = 0;
                        }
                        last_strum_sample = samples;
                        last_strum_key = k;

                        uint8_t mn = string_note[k];
                        jt_irq_off();
                        pluck_voice(k, mn, vel, false);
                        jt_irq_on();
                        key_midi_note[k] = mn;
                        if (cfg.midi_out) jt_midi_send(0x90, mn, vel);
                    }
                    if (up & b) {
                        release_string(k);
                        if (cfg.midi_out && key_midi_note[k]) {
                            jt_midi_send(0x80, key_midi_note[k], 0);
                            key_midi_note[k] = 0;
                        }
                    }
                }
            }

            /* Button lights */
            uint8_t want = 0;
            if (mod >= 0) {
                want = (uint8_t)(1u << mod);
            } else {
                if (strum_flash) { want |= JT_LED_OSC; strum_flash = 0; }
                if (ext_count >= 2 || cfg.free_chord) want |= JT_LED_LFO;
                if (cfg.env_follow) want |= JT_LED_FILTER;
                if (cfg.sustain_open) want |= JT_LED_AMP;
                if (arp_on && !arp_beat_flash) want |= JT_LED_ARP;
                arp_beat_flash = 0;
                if (drone_mask) want |= JT_LED_SETTINGS;
            }
            if (want != leds) { leds = want; jt_leds(leds); }

            /* Draw OLED */
            jt_oled_clear();
            if (mod >= 0) {
                int pct = saving ? (int)((ms - save_since) * 100u / SAVE_HOLD_MS) : -1;
                draw_modifier(mod, owns, pct);
            } else {
                const char *toast = (ms < toast_until) ? toast_buf : 0;
                draw_play(ms, stable, last_dir, ms < mute_until, toast);
            }
            jt_oled_flush();
        }
    }
}
