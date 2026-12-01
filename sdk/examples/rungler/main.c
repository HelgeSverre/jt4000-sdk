/* Rungler: a pocket Rob Hordijk Benjolin chaos acid organism + 24-stage allpass disperser.
 *
 * Two wide-range triangle/pulse VCOs (0.5 Hz..3 kHz) feed a comparator PWM stage and an 8-bit
 * XOR/LFSR Rungler shift register (2x oversampled at 64 kHz). Its top 3 bits drive an 8-level
 * R-2R DAC ("Rungle CV") that cross-modulates VCO1, VCO2, and an internal resonant SVF before
 * a wavefolder, 24-stage allpass laser disperser, 16 kHz delay/reverb, and the JT-4000's real
 * self-oscillating analog lowpass filter.
 *
 *   touch keys (BITFLIP)  keys 1..8 flip bits 0..7 of the live 8-bit Rungler shift register;
 *                         keys 9..16 load 8 curated chaos attractor presets
 *   touch keys (PITCH)    play VCO1 chromatically (B2..D4) while VCO2 & Rungler orbit in
 *                         Phrygian harmony around it
 *   SELECT turn           macro CHAOS / MUTATION wheel (sweeps cross-mod intensity)
 *   SELECT tap            FREEZE / UNFREEZE the 8-bit shift register clock
 *   CUTOFF, RESONANCE     hardware analog filter (full self-oscillating range), once moved
 *
 *   OSC      tap: cycle output mix (PWM, TRI+PWM, RUNGLE, RING, DISPERSE)
 *            hold + keys 1..5: pick mix | knobs: VCO1 Freq, VCO2 Freq | SELECT: Cross-FM depth
 *   LFO      tap: cycle Rungler loop (LOOP, CHAOS, LOCK)
 *            hold + keys 1..3: pick loop | knobs: Rungle->VCO1, Rungle->VCO2 | SELECT: Rungle->Filt
 *   FILTER   tap: toggle 24-stage Allpass Disperser laser on / off
 *            hold + knobs: Disperser Freq, Feedback/Delay mix | SELECT: internal SVF resonance
 *   AMP      tap: toggle Continuous DRONE vs Triggered GATE envelope (fires on Rungler steps/keys)
 *            hold + knobs: Decay, Drive/Wavefold | SELECT: Rungle CV slew
 *   ARP      tap: toggle Tempo-Locked Clock on VCO2 (SYNC) vs Free-Running Chaos (FREE)
 *            hold + SELECT: BPM (70..180)
 *   SETTINGS tap: toggle BITFLIP vs PITCH keyboard mode
 *            hold SETTINGS + hold SELECT (1 s): save patch to EEPROM (0x0600, tag RNGL)
 *
 * USB MIDI and the JT-4000M MIDI socket set VCO1 pitch and trigger the gate envelope on Note On;
 * CC 74 controls analog cutoff, CC 71 resonance, and CC 1 the macro Chaos wheel.
 */
#include "jt4000.h"
#include "jt_dsp.h"

#define SR ((float)JT_SAMPLE_RATE)
#define OS_SR (SR * 2.0f)                   /* 64 kHz 2x oversampled Benjolin core */
#define FX_SR 16000.0f
#define KEYS 16
#define DISP_STAGES 24
#define DELAY_LEN 4096                      /* 256 ms at 16 kHz (8 KiB) */
#define LISSA_N 56
#define VIS_DELAY_LEN 64                    /* 2 ms quadrature tap for Lissajous Y */
#define CV_HIST_N 64
#define STORE_AT 0x0600
#define STORE_TAG JT_TAG('R', 'N', 'G', 'L')
#define SAVE_HOLD_MS 1000u

enum { BTN_OSC, BTN_LFO, BTN_FILTER, BTN_AMP, BTN_ARP, BTN_SETTINGS, BTNS };
enum { MIX_PWM, MIX_TRI_PWM, MIX_RUNGLE, MIX_RING, MIX_DISPERSE, MIX_MODES };
enum { RUNGLE_LOOP, RUNGLE_CHAOS, RUNGLE_LOCK, RUNGLE_MODES };
enum { KEY_BITFLIP, KEY_PITCH, KEY_MODES };

static const char *const MIX_NAME[MIX_MODES] = {"PWM", "TRI+PWM", "RUNGLE", "RING", "DISPERSE"};
static const char *const MIX_SHORT[MIX_MODES] = {"PWM", "T+P", "RNG", "RNGM", "DSP"};
static const char *const RUNGLE_NAME[RUNGLE_MODES] = {"LOOP", "CHAOS", "LOCK"};
static const char *const RUNGLE_SHORT[RUNGLE_MODES] = {"LOOP", "CHAO", "LOCK"};
static const char *const PRESET_NAME[8] = {"R2D2", "ACID", "BUGS", "LASER", "DRONE", "BOUNC", "SCRM", "GOA"};
static const char *const PRESET_LONG[8] = {
    "R2-D2 CHAT", "ACID LOOP", "ALIEN BUGS", "LASER SWRM",
    "DRONE LOCK", "SUB BOUNCE", "MTL SCREAM", "GOA HYPNOT"
};
static const char *const NOTE_NAME[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

/* Phrygian Dominant (Goa) intervals in semitones for quantized 3-bit Rungle steps (0..7) */
static const float PHRYGIAN_8[8] = {0.0f, 1.0f, 4.0f, 5.0f, 7.0f, 8.0f, 10.0f, 12.0f};

/* Tempo-locked VCO2 clock ratios relative to BPM quarter-note Hz (bpm / 60) */
static const float SYNC_RATIOS[12] = {
    0.5f, 1.0f, 2.0f, 3.0f, 4.0f, 6.0f, 8.0f, 12.0f, 16.0f, 24.0f, 32.0f, 48.0f
};
static const char *const SYNC_LABEL[12] = {
    "1/2", "1/4", "1/8", "1/8T", "1/16", "16T", "1/32", "32T", "x16", "x24", "x32", "x48"
};

/* ---- persistent patch config ---- */
typedef struct {
    uint8_t mix_mode;
    uint8_t rungle_mode;
    uint8_t disperser_on;
    uint8_t gate_mode;
    uint8_t tempo_lock;
    uint8_t key_mode;
    uint8_t bpm;
    uint8_t preset_idx;
    uint8_t sr_seed;
    uint8_t _pad[3];
    float vco1_freq;
    float vco2_freq;
    float xfm;
    float r_to_vco1;
    float r_to_vco2;
    float r_to_filt;
    float disp_freq;
    float fx_mix;
    float svf_res;
    float decay;
    float drive;
    float slew;
    float chaos_macro;
} cfg_t;

/* 8 curated chaos attractor presets (keys 9..16 in BITFLIP mode) */
static const cfg_t PRESETS[8] = {
    /* 0: R2-D2 chatter — classic Benjolin chirps, bleeps & alien speech */
    {
        .mix_mode = MIX_TRI_PWM, .rungle_mode = RUNGLE_LOOP, .disperser_on = 1,
        .gate_mode = 0, .tempo_lock = 0, .key_mode = KEY_BITFLIP, .bpm = 138,
        .preset_idx = 0, .sr_seed = 0xA7,
        .vco1_freq = 0.62f, .vco2_freq = 0.34f, .xfm = 0.30f,
        .r_to_vco1 = 0.72f, .r_to_vco2 = 0.54f, .r_to_filt = 0.76f,
        .disp_freq = 0.48f, .fx_mix = 0.34f, .svf_res = 0.68f,
        .decay = 0.42f, .drive = 0.30f, .slew = 0.14f, .chaos_macro = 0.55f,
    },
    /* 1: Acid loop — locked 8-step squelching Goa acid bassline */
    {
        .mix_mode = MIX_PWM, .rungle_mode = RUNGLE_LOCK, .disperser_on = 0,
        .gate_mode = 1, .tempo_lock = 1, .key_mode = KEY_BITFLIP, .bpm = 138,
        .preset_idx = 1, .sr_seed = 0xD5,
        .vco1_freq = 0.52f, .vco2_freq = 0.38f, .xfm = 0.12f,
        .r_to_vco1 = 0.52f, .r_to_vco2 = 0.08f, .r_to_filt = 0.85f,
        .disp_freq = 0.38f, .fx_mix = 0.30f, .svf_res = 0.80f,
        .decay = 0.36f, .drive = 0.52f, .slew = 0.08f, .chaos_macro = 0.50f,
    },
    /* 2: Alien insect — rapid audio-rate cross-FM buzzing & LFSR clicks */
    {
        .mix_mode = MIX_RING, .rungle_mode = RUNGLE_CHAOS, .disperser_on = 1,
        .gate_mode = 0, .tempo_lock = 0, .key_mode = KEY_BITFLIP, .bpm = 144,
        .preset_idx = 2, .sr_seed = 0x6B,
        .vco1_freq = 0.78f, .vco2_freq = 0.58f, .xfm = 0.72f,
        .r_to_vco1 = 0.65f, .r_to_vco2 = 0.68f, .r_to_filt = 0.62f,
        .disp_freq = 0.68f, .fx_mix = 0.28f, .svf_res = 0.72f,
        .decay = 0.25f, .drive = 0.44f, .slew = 0.04f, .chaos_macro = 0.64f,
    },
    /* 3: Laser swarm — 24-stage allpass disperser sci-fi pew chirps */
    {
        .mix_mode = MIX_DISPERSE, .rungle_mode = RUNGLE_LOOP, .disperser_on = 1,
        .gate_mode = 1, .tempo_lock = 0, .key_mode = KEY_BITFLIP, .bpm = 140,
        .preset_idx = 3, .sr_seed = 0xB3,
        .vco1_freq = 0.48f, .vco2_freq = 0.30f, .xfm = 0.34f,
        .r_to_vco1 = 0.78f, .r_to_vco2 = 0.48f, .r_to_filt = 0.70f,
        .disp_freq = 0.40f, .fx_mix = 0.56f, .svf_res = 0.62f,
        .decay = 0.48f, .drive = 0.38f, .slew = 0.02f, .chaos_macro = 0.55f,
    },
    /* 4: Drone lock — deep throbbing harmonic chaos lock + space */
    {
        .mix_mode = MIX_TRI_PWM, .rungle_mode = RUNGLE_LOCK, .disperser_on = 1,
        .gate_mode = 0, .tempo_lock = 0, .key_mode = KEY_BITFLIP, .bpm = 126,
        .preset_idx = 4, .sr_seed = 0x99,
        .vco1_freq = 0.50f, .vco2_freq = 0.56f, .xfm = 0.42f,
        .r_to_vco1 = 0.24f, .r_to_vco2 = 0.26f, .r_to_filt = 0.56f,
        .disp_freq = 0.30f, .fx_mix = 0.62f, .svf_res = 0.58f,
        .decay = 0.75f, .drive = 0.36f, .slew = 0.72f, .chaos_macro = 0.48f,
    },
    /* 5: Sub-bounce — accelerating/decelerating sub-audio plunges */
    {
        .mix_mode = MIX_RUNGLE, .rungle_mode = RUNGLE_LOOP, .disperser_on = 1,
        .gate_mode = 1, .tempo_lock = 0, .key_mode = KEY_BITFLIP, .bpm = 136,
        .preset_idx = 5, .sr_seed = 0xE2,
        .vco1_freq = 0.45f, .vco2_freq = 0.23f, .xfm = 0.26f,
        .r_to_vco1 = 0.76f, .r_to_vco2 = 0.78f, .r_to_filt = 0.80f,
        .disp_freq = 0.34f, .fx_mix = 0.44f, .svf_res = 0.76f,
        .decay = 0.40f, .drive = 0.48f, .slew = 0.20f, .chaos_macro = 0.58f,
    },
    /* 6: Metallic scream — scorching comparator PWM + heavy wavefolder */
    {
        .mix_mode = MIX_PWM, .rungle_mode = RUNGLE_CHAOS, .disperser_on = 0,
        .gate_mode = 0, .tempo_lock = 0, .key_mode = KEY_BITFLIP, .bpm = 150,
        .preset_idx = 6, .sr_seed = 0x5F,
        .vco1_freq = 0.84f, .vco2_freq = 0.76f, .xfm = 0.84f,
        .r_to_vco1 = 0.80f, .r_to_vco2 = 0.82f, .r_to_filt = 0.66f,
        .disp_freq = 0.75f, .fx_mix = 0.26f, .svf_res = 0.74f,
        .decay = 0.50f, .drive = 0.76f, .slew = 0.05f, .chaos_macro = 0.72f,
    },
    /* 7: Goa hypnotist — 142 BPM Phrygian-stepped Rungler + laser delay */
    {
        .mix_mode = MIX_DISPERSE, .rungle_mode = RUNGLE_LOOP, .disperser_on = 1,
        .gate_mode = 1, .tempo_lock = 1, .key_mode = KEY_BITFLIP, .bpm = 142,
        .preset_idx = 7, .sr_seed = 0xC9,
        .vco1_freq = 0.58f, .vco2_freq = 0.38f, .xfm = 0.22f,
        .r_to_vco1 = 0.60f, .r_to_vco2 = 0.16f, .r_to_filt = 0.86f,
        .disp_freq = 0.52f, .fx_mix = 0.52f, .svf_res = 0.82f,
        .decay = 0.34f, .drive = 0.58f, .slew = 0.10f, .chaos_macro = 0.55f,
    },
};

static cfg_t cfg;

/* ---- helpers (no C stdlib) ---- */
static float clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }

/* Strict [0, 1) phase wrap before jt_sin(). Input must be finite and small-bounded. */
static float wrap01(float p) {
    int i = (int)p;
    p -= (float)i;
    if (p < 0.0f) p += 1.0f;
    if (p >= 1.0f) p = 0.0f;
    return p;
}

/* Explicit field copy so GCC -O2 never synthesizes memcpy under -nostdlib */
static void copy_cfg(cfg_t *dst, const cfg_t *src) {
    dst->mix_mode = src->mix_mode;
    dst->rungle_mode = src->rungle_mode;
    dst->disperser_on = src->disperser_on;
    dst->gate_mode = src->gate_mode;
    dst->tempo_lock = src->tempo_lock;
    dst->key_mode = src->key_mode;
    dst->bpm = src->bpm;
    dst->preset_idx = src->preset_idx;
    dst->sr_seed = src->sr_seed;
    dst->vco1_freq = src->vco1_freq;
    dst->vco2_freq = src->vco2_freq;
    dst->xfm = src->xfm;
    dst->r_to_vco1 = src->r_to_vco1;
    dst->r_to_vco2 = src->r_to_vco2;
    dst->r_to_filt = src->r_to_filt;
    dst->disp_freq = src->disp_freq;
    dst->fx_mix = src->fx_mix;
    dst->svf_res = src->svf_res;
    dst->decay = src->decay;
    dst->drive = src->drive;
    dst->slew = src->slew;
    dst->chaos_macro = src->chaos_macro;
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

/* ---- DSP state ---- */
static jt_svf_t svf;
static jt_reverb_t reverb;
static int16_t delay_buf[DELAY_LEN];
static jt_tape_t delay_tape;

/* 24-stage allpass disperser state */
static float disp_s[DISP_STAGES];
static float disp_fb_last;
static float dc_x, dc_y;

/* Benjolin core state */
static float vco1_ph, vco2_ph;
static float vco1_tri_last, vco2_tri_last;
static float rungle_cv;                     /* 0..1 slewed R-2R CV */
static float env_level = 1.0f;
static float step_ping;                     /* short impulse injected on shift step for laser mode */
static uint8_t prev_dac3;

/* Shared atomic / IRQ-protected state between main loop and render() */
static volatile uint32_t samples;
static volatile uint8_t sr_reg = 0xA7;      /* live 8-bit Rungler shift register */
static volatile uint8_t frozen;             /* SELECT tap freeze flag */
static volatile uint8_t bit_flash[8];       /* visual flash counters for flipped bits */
static volatile uint8_t step_flash;         /* LED pulse on shift clock */
static volatile uint8_t pitch_override;     /* 1 when PITCH key or MIDI note sets VCO1 pitch */
static volatile uint8_t pitch_held;         /* 1 while a PITCH key or MIDI note is held */
static volatile float pitch_hz = 110.0f;    /* target VCO1 Hz from PITCH key or MIDI */
static volatile uint8_t active_midi_note;   /* last MIDI/pitch note for display */
static volatile uint8_t env_trigger_req;    /* main loop requests envelope retrigger */

/* Visual buffers written by render(), read by OLED drawer */
static volatile int8_t lissa_x[LISSA_N];
static volatile int8_t lissa_y[LISSA_N];
static volatile uint8_t lissa_w;
static float vis_delay[VIS_DELAY_LEN];
static uint8_t vis_delay_w;
static volatile uint8_t cv_hist[CV_HIST_N];
static volatile uint8_t cv_hist_w;

/* Precomputed block parameters (written in main loop, read in render()) */
static struct {
    float vco1_base_hz;
    float vco2_base_hz;
    float xfm_oct;
    float r_vco1_oct;
    float r_vco2_oct;
    float r_filt_oct;
    float disp_a;
    float disp_fb;
    float fx_mix;
    float del_samples;
    float del_fb;
    float svf_res;
    float decay_mul;
    float drive;
    float slew_coeff;
    uint8_t mix_mode;
    uint8_t rungle_mode;
    uint8_t disperser_on;
    uint8_t gate_mode;
    uint8_t tempo_lock;
    uint8_t key_mode;
} P;

static float map_vco_hz(float v) {
    /* 0.5 Hz .. 3000 Hz logarithmic (12.55 octaves) */
    return 0.5f * jt_exp2(clampf(v, 0.0f, 1.0f) * 12.5507f);
}

static int sync_ratio_idx(float v) {
    int idx = (int)(clampf(v, 0.0f, 0.999f) * 12.0f);
    if (idx < 0) idx = 0;
    if (idx > 11) idx = 11;
    return idx;
}

static void sync_params(void) {
    /* Macro Chaos wheel (0..1, nominal 0.50 -> 1.0x) scales cross-FM and Rungle depths */
    float cm = 0.25f + 1.50f * cfg.chaos_macro;

    float v1_hz = map_vco_hz(cfg.vco1_freq);
    float v2_hz;
    if (cfg.tempo_lock) {
        float beat_hz = (float)cfg.bpm * (1.0f / 60.0f);
        v2_hz = beat_hz * SYNC_RATIOS[sync_ratio_idx(cfg.vco2_freq)];
    } else {
        v2_hz = map_vco_hz(cfg.vco2_freq);
    }

    /* 24-stage 1st-order allpass corner frequency (180..4800 Hz -> coefficient a in [-0.94, 0.25]) */
    float disp_hz = 180.0f * jt_exp2(clampf(cfg.disp_freq, 0.0f, 1.0f) * 4.74f);
    float x = 3.14159265f * disp_hz / SR;
    if (x > 1.1f) x = 1.1f;
    float x2 = x * x;
    float t = x * (1.0f + x2 * (0.33333333f + x2 * (0.13333333f + x2 * 0.05396825f)));
    float a = clampf((t - 1.0f) / (t + 1.0f), -0.94f, 0.40f);

    /* 16 kHz delay time: tempo-synced dotted 16th/8th when locked, else tracks disperser */
    float del_s;
    if (cfg.tempo_lock) {
        del_s = FX_SR * (45.0f / (float)cfg.bpm);           /* dotted 16th at 16 kHz */
        while (del_s > (float)(DELAY_LEN - 64)) del_s *= 0.5f;
    } else {
        del_s = 640.0f + 2600.0f * (1.0f - cfg.disp_freq);  /* 40..202 ms */
    }
    del_s = clampf(del_s, 128.0f, (float)(DELAY_LEN - 32));

    /* Exponential decay multiplier per 32 kHz sample: 25 ms .. 1.6 s */
    float dec_sec = 0.025f * jt_exp2(clampf(cfg.decay, 0.0f, 1.0f) * 6.0f);
    float dec_mul = jt_exp2(-6.64f / (dec_sec * SR));       /* -40 dB in dec_sec */
    dec_mul = clampf(dec_mul, 0.990f, 0.99985f);

    /* Slew coefficient per 32 kHz sample (0 = instant steps, 1 = syrupy glide) */
    float slew_ms = 0.4f + 160.0f * cfg.slew * cfg.slew;
    float slew_c = clampf(1.0f / (1.0f + slew_ms * (SR * 0.001f)), 0.0002f, 0.95f);

    jt_irq_off();
    P.vco1_base_hz = v1_hz;
    P.vco2_base_hz = v2_hz;
    P.xfm_oct = clampf(cfg.xfm * cm * 3.2f, 0.0f, 4.5f);
    P.r_vco1_oct = clampf(cfg.r_to_vco1 * cm * 3.8f, 0.0f, 5.0f);
    P.r_vco2_oct = clampf(cfg.r_to_vco2 * cm * 3.8f, 0.0f, 5.0f);
    P.r_filt_oct = clampf(cfg.r_to_filt * cm * 4.4f, 0.0f, 5.5f);
    P.disp_a = a;
    P.disp_fb = clampf(cfg.fx_mix * 0.44f, 0.0f, 0.44f);
    P.fx_mix = clampf(cfg.fx_mix * 0.72f, 0.0f, 0.72f);
    P.del_samples = del_s;
    P.del_fb = clampf(0.18f + cfg.fx_mix * 0.48f, 0.18f, 0.66f);
    P.svf_res = clampf(cfg.svf_res * 0.92f, 0.0f, 0.92f);
    P.decay_mul = dec_mul;
    P.drive = clampf(cfg.drive, 0.0f, 1.0f);
    P.slew_coeff = slew_c;
    P.mix_mode = cfg.mix_mode;
    P.rungle_mode = cfg.rungle_mode;
    P.disperser_on = cfg.disperser_on;
    P.gate_mode = cfg.gate_mode;
    P.tempo_lock = cfg.tempo_lock;
    P.key_mode = cfg.key_mode;
    reverb.decay = 0.25f + 0.62f * cfg.fx_mix;
    reverb.damp = 0.40f;
    jt_irq_on();
}

static void load_preset(int idx) {
    if (idx < 0 || idx >= 8) return;
    uint8_t keep_key_mode = cfg.key_mode;
    copy_cfg(&cfg, &PRESETS[idx]);
    cfg.key_mode = keep_key_mode;
    jt_irq_off();
    sr_reg = cfg.sr_seed;
    frozen = 0;
    env_level = 1.0f;
    step_ping = 0.7f;
    pitch_override = 0;
    pitch_held = 0;
    jt_irq_on();
    sync_params();
}

/* ---- audio render interrupt (64 samples = 2 ms) ---- */
static void render(int16_t *out, int n) {
    static float wet_now, wet_prev, half_in, del_lp;
    static int alt;
    static uint32_t vis_decim, cv_decim;

    /* Snapshot block parameters */
    float v1_base = pitch_override ? pitch_hz : P.vco1_base_hz;
    float v2_base = P.vco2_base_hz;
    float xfm_oct = P.xfm_oct;
    float r_v1_oct = P.r_vco1_oct;
    float r_v2_oct = P.r_vco2_oct;
    float r_f_oct = P.r_filt_oct;
    float disp_a = P.disp_a;
    float disp_fb = P.disp_fb;
    float fx_mix = P.fx_mix;
    float del_s = P.del_samples;
    float del_fb = P.del_fb;
    float svf_res = P.svf_res;
    float dec_mul = P.decay_mul;
    float drive = P.drive;
    float slew_c = P.slew_coeff;
    uint8_t mix_mode = P.mix_mode;
    uint8_t r_mode = P.rungle_mode;
    bool disp_active = (P.disperser_on != 0) || (mix_mode == MIX_DISPERSE);
    bool gate_on = (P.gate_mode != 0);
    bool quant_phryg = (P.tempo_lock != 0) || (P.key_mode == KEY_PITCH && pitch_override != 0);

    if (env_trigger_req) {
        env_trigger_req = 0;
        env_level = 1.0f;
        step_ping = 0.85f;
    }

    for (int i = 0; i < n; i++) {
        samples++;

        /* 3-bit R-2R DAC from top 3 bits of the 8-bit shift register */
        uint8_t sr = sr_reg;
        uint8_t dac3 = (uint8_t)((sr >> 5) & 7u);
        float rungle_target = (float)dac3 * (1.0f / 7.0f);
        rungle_cv += (rungle_target - rungle_cv) * slew_c;
        float r_bi = rungle_cv * 2.0f - 1.0f;

        /* Update internal SVF every 16 samples (0.5 ms) so fast Rungler steps sweep smoothly */
        if ((i & 15) == 0) {
            float filt_oct = r_bi * r_f_oct + (gate_on ? env_level * 2.2f : 0.6f);
            float svf_hz = clampf(480.0f * jt_exp2(filt_oct), 45.0f, 11000.0f);
            jt_svf_set(&svf, svf_hz, svf_res, SR);
        }

        /* Compute Rungle-modulated base frequencies once per 32 kHz sample */
        float v1_r_oct;
        if (quant_phryg) {
            /* Quantize Rungle steps to Phrygian Dominant intervals scaled by r_to_vco1 */
            float semi = PHRYGIAN_8[dac3] * clampf(r_v1_oct * 0.45f, 0.0f, 2.0f);
            v1_r_oct = semi * (1.0f / 12.0f);
        } else {
            v1_r_oct = r_bi * r_v1_oct;
        }
        float v1_nom = clampf(v1_base * jt_exp2(v1_r_oct), 0.35f, 11000.0f);
        float v2_nom = clampf(v2_base * jt_exp2(r_bi * r_v2_oct), 0.35f, 11000.0f);

        /* ---- 2x oversampled Benjolin core (64 kHz) ---- */
        float os_acc = 0.0f;
        float t1 = vco1_tri_last;
        float t2 = vco2_tri_last;

        for (int os = 0; os < 2; os++) {
            /* Cross-FM (bounded linear+exp approximation at 64 kHz: ultra-fast & crisp) */
            float fm1 = 1.0f + clampf(t2 * xfm_oct * 0.65f, -0.88f, 3.8f);
            float fm2 = 1.0f + clampf(t1 * xfm_oct * 0.55f, -0.88f, 3.8f);
            float inc1 = clampf(v1_nom * fm1 * (1.0f / OS_SR), 0.000004f, 0.24f);
            float inc2 = clampf(v2_nom * fm2 * (1.0f / OS_SR), 0.000004f, 0.24f);

            vco1_ph += inc1;
            if (vco1_ph >= 1.0f) vco1_ph -= 1.0f;
            vco2_ph += inc2;
            bool v2_rise = false;
            if (vco2_ph >= 1.0f) {
                vco2_ph -= 1.0f;
                v2_rise = true;
            }

            t1 = vco1_ph < 0.5f ? (4.0f * vco1_ph - 1.0f) : (3.0f - 4.0f * vco1_ph);
            t2 = vco2_ph < 0.5f ? (4.0f * vco2_ph - 1.0f) : (3.0f - 4.0f * vco2_ph);
            uint8_t p1 = (vco1_ph < 0.5f) ? 1u : 0u;

            /* 8-bit Rungler Shift Register clocked on VCO2 rising edge */
            if (v2_rise && !frozen) {
                uint8_t s = sr_reg;
                uint8_t bit7 = (uint8_t)((s >> 7) & 1u);
                uint8_t in_bit;
                if (r_mode == RUNGLE_LOOP) {
                    in_bit = (uint8_t)(p1 ^ bit7);
                } else if (r_mode == RUNGLE_CHAOS) {
                    /* 3-tap LFSR chaos XORed with VCO1 pulse */
                    uint8_t fb = (uint8_t)(((s >> 7) ^ (s >> 5) ^ (s >> 4)) & 1u);
                    in_bit = (uint8_t)(p1 ^ fb);
                } else {
                    /* RUNGLE_LOCK: rotate the 8-bit pattern endlessly without mutation */
                    in_bit = bit7;
                }
                s = (uint8_t)((s << 1) | in_bit);
                sr_reg = s;
                step_flash = 1;

                uint8_t new_dac = (uint8_t)((s >> 5) & 7u);
                if (gate_on && (new_dac != prev_dac3 || P.tempo_lock)) {
                    env_level = 1.0f;
                }
                if (new_dac != prev_dac3) {
                    step_ping = 0.75f;
                    prev_dac3 = new_dac;
                }
            }

            /* Classic Benjolin comparator PWM + selected output mix */
            float pwm = (t1 > t2) ? 1.0f : -1.0f;
            float sig;
            switch (mix_mode) {
            case MIX_PWM:
                sig = pwm * 0.85f;
                break;
            case MIX_TRI_PWM:
                sig = 0.45f * t1 + 0.25f * t2 + 0.45f * pwm;
                break;
            case MIX_RUNGLE:
                sig = 0.65f * r_bi + 0.45f * pwm + 0.20f * t1;
                break;
            case MIX_RING:
                sig = 0.82f * (t1 * t2) + 0.35f * pwm;
                break;
            default: /* MIX_DISPERSE: pulse edges + step impulse for intense laser dispersion */
                sig = 0.58f * pwm + 0.35f * r_bi + step_ping * 0.75f;
                step_ping *= 0.88f;
                break;
            }
            os_acc += sig;
        }
        vco1_tri_last = t1;
        vco2_tri_last = t2;
        float x = os_acc * 0.5f;

        /* Internal resonant SVF (LP + subtle BP bite) */
        jt_svf_next(&svf, jt_softclip(x * 0.82f));
        float filt = 0.78f * svf.low + 0.28f * svf.band;

        /* Drive / sine wavefolder (wrap phase strictly into [0, 1) before jt_sin) */
        float shaped;
        if (drive < 0.05f) {
            shaped = filt;
        } else {
            float fold_gain = 0.55f + 2.4f * drive * drive;
            float f_in = clampf(filt * fold_gain, -6.0f, 6.0f);
            float folded = jt_sin(wrap01(f_in * 0.25f));
            shaped = filt * (1.0f - drive * 0.65f) + folded * (drive * 0.85f);
        }

        /* Gate / Drone envelope */
        float amp;
        if (gate_on) {
            amp = 0.08f + 0.92f * env_level;
            if (!pitch_held) env_level *= dec_mul;
            else env_level = env_level * 0.9992f + 0.35f * 0.0008f;
        } else {
            amp = 1.0f;
            env_level = 1.0f;
        }
        float dry = shaped * amp;

        /* 24-stage Allpass Phase Disperser (psy-laser / spring-tank transient smear) */
        if (disp_active) {
            float d = dry + jt_softclip(disp_fb_last) * disp_fb;
            float a = disp_a;
            for (int k = 0; k < DISP_STAGES; k++) {
                float y_ap = a * d + disp_s[k];
                disp_s[k] = d - a * y_ap;
                d = y_ap;
            }
            disp_fb_last = d;
            /* DC blocker after feedback chain */
            float dc = d - dc_x + 0.995f * dc_y;
            dc_x = d;
            dc_y = dc;
            dry = (mix_mode == MIX_DISPERSE) ? dc : (0.30f * dry + 0.78f * dc);
        }

        /* 16 kHz Delay + Reverb (every other sample, pre-DAC) */
        float y;
        if (alt ^= 1) {
            half_in = dry;
            y = dry + 0.5f * (wet_prev + wet_now) * fx_mix;
        } else {
            float fx_in = 0.5f * (half_in + dry);
            float del = jt_tape_read(&delay_tape, del_s);
            del_lp += (del - del_lp) * 0.45f;
            jt_tape_write(&delay_tape, jt_softclip(fx_in + del_lp * del_fb));
            float rev = jt_reverb_next(&reverb, fx_in + 0.38f * del_lp);
            wet_prev = wet_now;
            wet_now = 0.58f * del_lp + 0.55f * rev;
            y = dry + wet_prev * fx_mix;
        }

        /* Master softclip scaled to keep WAV peak cleanly in 0.70..0.95 */
        y = jt_softclip(y * 1.10f);
        out[i] = (int16_t)(y * 28200.0f);

        /* Lissajous quadrature delay & trail capture (every 6 samples = 5.33 kHz -> 10.5 ms) */
        float y_quad = vis_delay[vis_delay_w];
        vis_delay[vis_delay_w] = y;
        vis_delay_w = (uint8_t)((vis_delay_w + 1u) & (VIS_DELAY_LEN - 1u));

        if (++vis_decim >= 6u) {
            vis_decim = 0;
            float p1q = vco1_ph + 0.25f;
            if (p1q >= 1.0f) p1q -= 1.0f;
            float t1q = p1q < 0.5f ? (4.0f * p1q - 1.0f) : (3.0f - 4.0f * p1q);
            float ly_osc = (v2_nom < 35.0f) ? (0.55f * t1q + 0.45f * t2) : t2;
            float lx = clampf(0.55f * t1 + 0.62f * y, -1.0f, 1.0f);
            float ly = clampf(0.55f * ly_osc + 0.62f * y_quad, -1.0f, 1.0f);
            uint8_t w = lissa_w;
            lissa_x[w] = (int8_t)(lx * 13.0f);
            lissa_y[w] = (int8_t)(ly * 13.0f);
            lissa_w = (uint8_t)((w + 1u) % LISSA_N);
        }

        /* Rungle R-2R CV trace capture (~14 ms per pixel -> ~0.9 s window) */
        if (++cv_decim >= 448u) {
            cv_decim = 0;
            uint8_t cw = cv_hist_w;
            cv_hist[cw] = (uint8_t)(clampf(rungle_cv, 0.0f, 1.0f) * 9.0f + 0.5f);
            cv_hist_w = (uint8_t)((cw + 1u) & (CV_HIST_N - 1u));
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
        if (fill > 0) rect_fill(x + 2, y + 2, fill, h - 4, true);
    } else {
        int cx = x + 2 + fill;
        if (cx > x + w - 3) cx = x + w - 3;
        jt_oled_line(cx, y + 1, cx, y + h - 2, true);
        if (fill > 2) jt_oled_line(x + 2, y + h / 2, cx, y + h / 2, true);
    }
}

/* Draw the 32x32 cybernetic Lissajous alien attractor on the left panel (x = 0..33) */
static void draw_lissajous(void) {
    /* Corner viewfinder brackets */
    jt_oled_line(0, 0, 4, 0, true);   jt_oled_line(0, 0, 0, 4, true);
    jt_oled_line(29, 0, 33, 0, true); jt_oled_line(33, 0, 33, 4, true);
    jt_oled_line(0, 31, 4, 31, true); jt_oled_line(0, 27, 0, 31, true);
    jt_oled_line(29, 31, 33, 31, true); jt_oled_line(33, 27, 33, 31, true);

    /* Subtle center anchor dot */
    int cx = 16, cy = 15;
    jt_oled_pixel(cx, cy, true);

    uint8_t w = lissa_w;
    int prev_x = 0, prev_y = 0;
    for (int k = 0; k < LISSA_N - 2; k++) {
        uint8_t idx = (uint8_t)((w + 2u + (uint8_t)k) % LISSA_N);
        int px = cx + (int)lissa_x[idx];
        int py = cy - (int)lissa_y[idx];
        if (px < 2) px = 2;
        if (px > 31) px = 31;
        if (py < 2) py = 2;
        if (py > 29) py = 29;
        if (k > 0) {
            jt_oled_line(prev_x, prev_y, px, py, true);
        } else {
            jt_oled_pixel(px, py, true);
        }
        prev_x = px;
        prev_y = py;
    }
    /* Glowing bright head dot */
    rect_fill(prev_x - 1, prev_y - 1, 2, 2, true);
}

static void draw_play(const char *toast) {
    /* Left: live alien Lissajous attractor */
    draw_lissajous();

    /* Dotted vertical cybernetic divider at x = 35 */
    for (int y = 0; y < 32; y += 2) jt_oled_pixel(35, y, true);

    /* Top header (x = 38..127, y = 0..7): 11 chars max */
    if (toast) {
        jt_oled_text(38, 0, toast);
    } else {
        const char *mtag = frozen ? "FRZ!" : RUNGLE_SHORT[cfg.rungle_mode];
        jt_oled_text(38, 0, mtag);
        if (cfg.key_mode == KEY_PITCH && pitch_override) {
            char nb[8], *p = nb, *e = nb + sizeof nb - 1;
            int n = active_midi_note;
            p = append_str(p, NOTE_NAME[n % 12], e);
            append_int(p, (n / 12) - 1, e);
            jt_oled_text(74, 0, nb);
        } else {
            jt_oled_text(74, 0, PRESET_NAME[cfg.preset_idx]);
        }
        /* Tiny right-side mode badge: P (Pitch) or B (Bitflip) */
        int bx = 119;
        rect_fill(bx, 0, 9, 8, true);
        jt_oled_pixel(bx, 0, false);
        jt_oled_pixel(bx + 8, 0, false);
        /* Draw crisp 5x5 'B' or 'P' inverted inside the badge */
        if (cfg.key_mode == KEY_PITCH) {
            jt_oled_line(bx + 2, 1, bx + 2, 6, false);
            jt_oled_line(bx + 2, 1, bx + 5, 1, false);
            jt_oled_line(bx + 2, 4, bx + 5, 4, false);
            jt_oled_line(bx + 6, 2, bx + 6, 3, false);
        } else {
            jt_oled_line(bx + 2, 1, bx + 2, 6, false);
            jt_oled_line(bx + 2, 1, bx + 5, 1, false);
            jt_oled_line(bx + 2, 3, bx + 5, 3, false);
            jt_oled_line(bx + 2, 6, bx + 5, 6, false);
            jt_oled_pixel(bx + 6, 2, false);
            jt_oled_line(bx + 6, 4, bx + 6, 5, false);
        }
    }

    /* Middle: 8 glowing bit-cells of the live Rungler shift register (bits 0..7 -> keys 1..8) */
    uint8_t sr = sr_reg;
    for (int k = 0; k < 8; k++) {
        int x = 38 + k * 11;
        int y = 9;
        bool on = ((sr >> k) & 1u) != 0;
        bool fl = (bit_flash[k] > 0);
        rect_frame(x, y, 9, 9);
        if (fl) {
            /* Bright inverted flash when finger flips this bit */
            rect_fill(x + 1, y + 1, 7, 7, true);
            if (!on) rect_fill(x + 3, y + 3, 3, 3, false);
        } else if (on) {
            rect_fill(x + 2, y + 2, 5, 5, true);
        } else {
            jt_oled_pixel(x + 4, y + 4, true);
        }
    }
    /* Highlight bracket beneath top 3 bits (5, 6, 7) that drive the 3-bit R-2R DAC */
    jt_oled_line(38 + 5 * 11, 19, 38 + 7 * 11 + 8, 19, true);

    /* Bottom left (x = 38..101, y = 21..31): scrolling 8-level R-2R stepped voltage trace */
    uint8_t cw = cv_hist_w;
    int prev_y = 30 - (int)cv_hist[cw];
    for (int i = 0; i < CV_HIST_N; i++) {
        uint8_t idx = (uint8_t)((cw + (uint8_t)i) & (CV_HIST_N - 1u));
        int py = 30 - (int)cv_hist[idx];
        if (py < 21) py = 21;
        if (py > 30) py = 30;
        int px = 38 + i;
        if (i > 0 && py != prev_y) {
            jt_oled_line(px, prev_y, px, py, true);
        } else {
            jt_oled_pixel(px, py, true);
        }
        prev_y = py;
    }

    /* Bottom right (x = 105..127, y = 21..31): Chaos macro meter + active FX flags */
    rect_frame(105, 21, 23, 5);
    int cfill = (int)(clampf(cfg.chaos_macro, 0.0f, 1.0f) * 19.0f + 0.5f);
    if (cfill > 0) rect_fill(107, 23, cfill, 1, true);

    /* 3 compact status pips below Chaos bar: Disperser, Gate, Tempo-Sync */
    /* D */
    rect_frame(105, 27, 7, 5);
    if (cfg.disperser_on || cfg.mix_mode == MIX_DISPERSE) rect_fill(107, 29, 3, 1, true);
    /* G */
    rect_frame(113, 27, 7, 5);
    if (cfg.gate_mode) rect_fill(115, 29, 3, 1, true);
    /* S */
    rect_frame(121, 27, 7, 5);
    if (cfg.tempo_lock) rect_fill(123, 29, 3, 1, true);
}

static void draw_modifier(int mod, const int owns[2], int save_pct) {
    char line[20], *p, *end = line + sizeof line - 1;

    if (save_pct >= 0) {
        jt_oled_text(0, 0, "SAVE TO EEPROM");
        draw_bar(0, 13, 128, 9, (float)save_pct * 0.01f, true);
        jt_oled_text(0, 24, "HOLD TO CONFIRM");
        return;
    }

    switch (mod) {
    case BTN_OSC:
        p = append_str(line, "OSC ", end);
        p = append_str(p, MIX_SHORT[cfg.mix_mode], end);
        p = append_str(p, " FM:", end);
        append_int(p, (int)(cfg.xfm * 100.0f + 0.5f), end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 11, "VCO1");
        draw_bar(42, 11, 86, 7, cfg.vco1_freq, owns[0] != 0);
        jt_oled_text(0, 22, cfg.tempo_lock ? SYNC_LABEL[sync_ratio_idx(cfg.vco2_freq)] : "VCO2");
        draw_bar(42, 22, 86, 7, cfg.vco2_freq, owns[1] != 0);
        break;
    case BTN_LFO:
        p = append_str(line, "RNG ", end);
        p = append_str(p, RUNGLE_SHORT[cfg.rungle_mode], end);
        p = append_str(p, " FL:", end);
        append_int(p, (int)(cfg.r_to_filt * 100.0f + 0.5f), end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 11, "R>V1");
        draw_bar(42, 11, 86, 7, cfg.r_to_vco1, owns[0] != 0);
        jt_oled_text(0, 22, "R>V2");
        draw_bar(42, 22, 86, 7, cfg.r_to_vco2, owns[1] != 0);
        break;
    case BTN_FILTER:
        p = append_str(line, "DSP ", end);
        p = append_str(p, cfg.disperser_on ? "ON " : "OFF", end);
        p = append_str(p, " Q:", end);
        append_int(p, (int)(cfg.svf_res * 100.0f + 0.5f), end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 11, "FREQ");
        draw_bar(42, 11, 86, 7, cfg.disp_freq, owns[0] != 0);
        jt_oled_text(0, 22, "FX");
        draw_bar(42, 22, 86, 7, cfg.fx_mix, owns[1] != 0);
        break;
    case BTN_AMP:
        p = append_str(line, cfg.gate_mode ? "GATE " : "DRON ", end);
        p = append_str(p, "SLW:", end);
        append_int(p, (int)(cfg.slew * 100.0f + 0.5f), end);
        jt_oled_text(0, 0, line);
        jt_oled_text(0, 11, "DCAY");
        draw_bar(42, 11, 86, 7, cfg.decay, owns[0] != 0);
        jt_oled_text(0, 22, "FOLD");
        draw_bar(42, 22, 86, 7, cfg.drive, owns[1] != 0);
        break;
    case BTN_ARP:
        p = append_str(line, "CLK ", end);
        append_str(p, cfg.tempo_lock ? "BPM SYNC" : "FREE RUN", end);
        jt_oled_text(0, 0, line);
        p = append_str(line, "BPM: ", end);
        append_int(p, cfg.bpm, end);
        jt_oled_text(0, 12, line);
        p = append_str(line, "VCO2 DIV: ", end);
        append_str(p, SYNC_LABEL[sync_ratio_idx(cfg.vco2_freq)], end);
        jt_oled_text(0, 23, line);
        break;
    default:
        p = append_str(line, "KEYS: ", end);
        append_str(p, cfg.key_mode == KEY_PITCH ? "PITCH" : "BITFLIP", end);
        jt_oled_text(0, 0, line);
        p = append_str(line, "PRE: ", end);
        append_str(p, PRESET_LONG[cfg.preset_idx], end);
        jt_oled_text(0, 11, line);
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

/* Per-key debouncer: 2 equal reads to press, 3 empty reads to release */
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

/* Clear float array without GCC synthesizing memset under -nostdlib */
static void clear_floats(float *buf, int len) {
    volatile float *p = buf;
    for (int i = 0; i < len; i++) p[i] = 0.0f;
}

int main(void) {
    uint8_t btn_held = 0, leds = 0xFF, ev[4];
    uint16_t touched = 0;
    int32_t enc_last;
    int anchor[2], owns[2] = {0, 0};
    float filter_knob[2] = {0.88f, 0.28f};  /* open, slightly resonant on boot until moved */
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
    static char toast_buf[14];
    int ext_note = -1;

    jt_init();
    copy_cfg(&cfg, &PRESETS[0]);
    if (jt_store_load(STORE_AT, STORE_TAG, &cfg, sizeof cfg)) {
        /* Sanity-clamp loaded patch */
        if (cfg.mix_mode >= MIX_MODES) cfg.mix_mode = MIX_TRI_PWM;
        if (cfg.rungle_mode >= RUNGLE_MODES) cfg.rungle_mode = RUNGLE_LOOP;
        if (cfg.disperser_on > 1) cfg.disperser_on = 1;
        if (cfg.gate_mode > 1) cfg.gate_mode = 0;
        if (cfg.tempo_lock > 1) cfg.tempo_lock = 0;
        if (cfg.key_mode >= KEY_MODES) cfg.key_mode = KEY_BITFLIP;
        if (cfg.bpm < 70 || cfg.bpm > 180) cfg.bpm = 138;
        if (cfg.preset_idx >= 8) cfg.preset_idx = 0;
        if (cfg.sr_seed == 0) cfg.sr_seed = 0xA7;
    }

    clear_floats(disp_s, DISP_STAGES);
    clear_floats(vis_delay, VIS_DELAY_LEN);
    jt_tape_init(&delay_tape, delay_buf, DELAY_LEN);
    sr_reg = cfg.sr_seed;
    sync_params();
    jt_filter((uint16_t)(filter_knob[0] * 1000.0f), (uint16_t)(filter_knob[1] * 1000.0f));
    jt_audio_init(render);
    jt_usb_init();

    /* Settle inputs at startup so bogus initial readings are ignored */
    for (int i = 0; i < 6; i++) { btn_held = read_buttons(); jt_delay_ms(8); }
    enc_last = jt_encoder();
    anchor[0] = jt_pot(JT_ADC_CUTOFF);
    anchor[1] = jt_pot(JT_ADC_RESONANCE);

    for (;;) {
        jt_delay_ms(4);
        uint32_t ms = samples / 32u;

        /* Incoming MIDI (USB or JT-4000M DIN socket) */
        while (jt_midi_get(ev)) {
            int kind = ev[0] & 0x0F;
            uint8_t d1 = ev[2], d2 = ev[3];
            if (kind == 9 && d2 > 0) {
                ext_note = d1;
                active_midi_note = d1;
                jt_irq_off();
                pitch_hz = clampf(jt_note_hz((float)d1), 16.0f, 4000.0f);
                pitch_override = 1;
                pitch_held = 1;
                env_trigger_req = 1;
                jt_irq_on();
            } else if (kind == 8 || (kind == 9 && d2 == 0)) {
                if (ext_note == (int)d1) {
                    ext_note = -1;
                    jt_irq_off();
                    pitch_held = 0;
                    jt_irq_on();
                }
            } else if (kind == 0xB) {
                /* CC 74 = analog cutoff, CC 71 = analog resonance, CC 1 = Chaos macro */
                if (d1 == 74) filter_knob[0] = (float)d2 * (1.0f / 127.0f);
                else if (d1 == 71) filter_knob[1] = (float)d2 * (1.0f / 127.0f);
                else if (d1 == 1) {
                    cfg.chaos_macro = (float)d2 * (1.0f / 127.0f);
                    sync_params();
                }
            }
        }

        /* Poll controls every ~8 ms (256 audio samples) */
        if (samples - polled >= 256u) {
            polled = samples;

            for (int k = 0; k < 8; k++)
                if (bit_flash[k] > 0) bit_flash[k]--;

            uint8_t now = read_buttons();
            uint8_t pressed = (uint8_t)(now & ~btn_held);
            uint8_t released = (uint8_t)(btn_held & ~now);
            btn_held = now;
            bool escape = (now & 1) && (now & 32);

            uint16_t stable = debounce_keys(jt_keyboard());
            uint16_t down = (uint16_t)(stable & ~touched);
            uint16_t up = (uint16_t)(touched & ~stable);
            touched = stable;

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
                                cfg.mix_mode = (uint8_t)((cfg.mix_mode + 1) % MIX_MODES);
                                sync_params();
                                tp = append_str(tp, "MIX ", te);
                                append_str(tp, MIX_NAME[cfg.mix_mode], te);
                                break;
                            case BTN_LFO:
                                cfg.rungle_mode = (uint8_t)((cfg.rungle_mode + 1) % RUNGLE_MODES);
                                frozen = 0;
                                sync_params();
                                tp = append_str(tp, "RNG ", te);
                                append_str(tp, RUNGLE_NAME[cfg.rungle_mode], te);
                                break;
                            case BTN_FILTER:
                                cfg.disperser_on = !cfg.disperser_on;
                                sync_params();
                                append_str(tp, cfg.disperser_on ? "LASER ON" : "LASER OFF", te);
                                break;
                            case BTN_AMP:
                                cfg.gate_mode = !cfg.gate_mode;
                                sync_params();
                                append_str(tp, cfg.gate_mode ? "GATE ENV" : "DRONE ON", te);
                                break;
                            case BTN_ARP:
                                cfg.tempo_lock = !cfg.tempo_lock;
                                sync_params();
                                if (cfg.tempo_lock) {
                                    tp = append_str(tp, "SYNC ", te);
                                    append_int(tp, cfg.bpm, te);
                                } else {
                                    append_str(tp, "FREE CHAOS", te);
                                }
                                break;
                            case BTN_SETTINGS:
                                cfg.key_mode = (uint8_t)((cfg.key_mode + 1) % KEY_MODES);
                                if (cfg.key_mode == KEY_BITFLIP) {
                                    jt_irq_off();
                                    pitch_override = 0;
                                    pitch_held = 0;
                                    jt_irq_on();
                                }
                                sync_params();
                                append_str(tp, cfg.key_mode == KEY_PITCH ? "KEYS PITCH" : "KEYS BFLIP", te);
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

            /* SELECT press: tap = FREEZE/UNFREEZE; SETTINGS + hold SELECT (1 s) = save EEPROM */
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
                    frozen = !frozen;
                    append_str(toast_buf, frozen ? "SR FROZEN" : "SR UNFREEZ", toast_buf + sizeof toast_buf - 1);
                    toast_until = ms + 650u;
                }
                sel_down = false;
                saving = false;
            }

            /* 1-second save countdown */
            if (saving) {
                if (mod != BTN_SETTINGS || !(now & 64)) {
                    saving = false;
                } else if (ms - save_since >= SAVE_HOLD_MS) {
                    cfg.sr_seed = sr_reg ? sr_reg : 0xA7;
                    bool ok = jt_store_save(STORE_AT, STORE_TAG, &cfg, sizeof cfg);
                    append_str(toast_buf, ok ? "PATCH SAVD" : "SAVE FAIL", toast_buf + sizeof toast_buf - 1);
                    toast_until = ms + 900u;
                    saving = false;
                }
            }

            /* SELECT encoder turn (8 counts per click, keep remainder) */
            int steps = (int)((jt_encoder() - enc_last) / 8);
            if (steps) {
                enc_last += steps * 8;
                if (mod < 0) {
                    sel_acted = true;
                    cfg.chaos_macro = clampf(cfg.chaos_macro + 0.04f * (float)steps, 0.0f, 1.0f);
                    sync_params();
                    char *tp = toast_buf, *te = toast_buf + sizeof toast_buf - 1;
                    tp = append_str(tp, "CHAOS ", te);
                    tp = append_int(tp, (int)(cfg.chaos_macro * 100.0f + 0.5f), te);
                    append_str(tp, "%", te);
                    toast_until = ms + 550u;
                } else {
                    btn_acted = true;
                    switch (mod) {
                    case BTN_OSC:
                        cfg.xfm = clampf(cfg.xfm + 0.04f * (float)steps, 0.0f, 1.0f);
                        break;
                    case BTN_LFO:
                        cfg.r_to_filt = clampf(cfg.r_to_filt + 0.04f * (float)steps, 0.0f, 1.0f);
                        break;
                    case BTN_FILTER:
                        cfg.svf_res = clampf(cfg.svf_res + 0.04f * (float)steps, 0.0f, 1.0f);
                        break;
                    case BTN_AMP:
                        cfg.slew = clampf(cfg.slew + 0.04f * (float)steps, 0.0f, 1.0f);
                        break;
                    case BTN_ARP: {
                        int bpm = (int)cfg.bpm + steps * 2;
                        cfg.bpm = (uint8_t)(bpm < 70 ? 70 : bpm > 180 ? 180 : bpm);
                        break;
                    }
                    case BTN_SETTINGS:
                        load_preset(((int)cfg.preset_idx + steps % 8 + 8) % 8);
                        break;
                    }
                    sync_params();
                }
            }

            /* Knobs with takeover on modifier change */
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
                    case BTN_OSC:    if (i == 0) cfg.vco1_freq = v; else cfg.vco2_freq = v; break;
                    case BTN_LFO:    if (i == 0) cfg.r_to_vco1 = v; else cfg.r_to_vco2 = v; break;
                    case BTN_FILTER: if (i == 0) cfg.disp_freq = v; else cfg.fx_mix = v; break;
                    case BTN_AMP:    if (i == 0) cfg.decay = v; else cfg.drive = v; break;
                    default:         params_dirty = false; break;
                    }
                }
            }
            if (params_dirty) sync_params();

            /* Hardware analog filter: full 0..1000 range so resonance self-oscillates */
            jt_filter((uint16_t)(clampf(filter_knob[0], 0.0f, 1.0f) * 1000.0f),
                      (uint16_t)(clampf(filter_knob[1], 0.0f, 1.0f) * 1000.0f));

            /* Touch keys */
            if (mod >= 0) {
                int k = jt_keyboard_lowest(down);
                if (k >= 0) {
                    btn_acted = true;
                    if (mod == BTN_OSC && k < MIX_MODES) {
                        cfg.mix_mode = (uint8_t)k;
                        sync_params();
                    } else if (mod == BTN_LFO && k < RUNGLE_MODES) {
                        cfg.rungle_mode = (uint8_t)k;
                        frozen = 0;
                        sync_params();
                    }
                }
            } else if (cfg.key_mode == KEY_BITFLIP) {
                /* BITFLIP mode: keys 0..7 flip bits 0..7 live; keys 8..15 load chaos attractors */
                for (int k = 0; k < KEYS; k++) {
                    if (!(down & JT_KEYBOARD_BIT(k))) continue;
                    if (k < 8) {
                        jt_irq_off();
                        sr_reg ^= (uint8_t)(1u << k);
                        env_trigger_req = 1;
                        jt_irq_on();
                        bit_flash[k] = 10;
                    } else {
                        int pidx = k - 8;
                        load_preset(pidx);
                        append_str(toast_buf, PRESET_LONG[pidx], toast_buf + sizeof toast_buf - 1);
                        toast_until = ms + 850u;
                    }
                }
            } else {
                /* PITCH mode: keys play VCO1 chromatically (B2..D4) while Rungler orbits */
                int k = jt_keyboard_lowest(down);
                if (k >= 0) {
                    uint8_t mn = (uint8_t)(47 + k);
                    active_midi_note = mn;
                    jt_irq_off();
                    pitch_hz = jt_note_hz((float)mn);
                    pitch_override = 1;
                    pitch_held = 1;
                    env_trigger_req = 1;
                    jt_irq_on();
                } else if (up && !stable && ext_note < 0) {
                    jt_irq_off();
                    pitch_held = 0;
                    jt_irq_on();
                }
            }

            /* Button lights */
            uint8_t want = 0;
            if (mod >= 0) {
                want = (uint8_t)(1u << mod);
            } else {
                if (step_flash) { want |= JT_LED_LFO; step_flash = 0; }
                if (cfg.mix_mode == MIX_DISPERSE || cfg.mix_mode == MIX_RING) want |= JT_LED_OSC;
                if (cfg.disperser_on) want |= JT_LED_FILTER;
                if (cfg.gate_mode) want |= JT_LED_AMP;
                if (cfg.tempo_lock) want |= JT_LED_ARP;
                if (cfg.key_mode == KEY_PITCH || frozen) want |= JT_LED_SETTINGS;
            }
            if (want != leds) { leds = want; jt_leds(leds); }

            /* Draw OLED */
            jt_oled_clear();
            if (mod >= 0) {
                int pct = saving ? (int)((ms - save_since) * 100u / SAVE_HOLD_MS) : -1;
                draw_modifier(mod, owns, pct);
            } else {
                const char *toast = (ms < toast_until) ? toast_buf : 0;
                draw_play(toast);
            }
            jt_oled_flush();
        }
    }
}
