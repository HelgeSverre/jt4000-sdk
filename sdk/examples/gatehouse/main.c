/* gatehouse: a gated-reverb drum and stab box.
 *
 * Every hit goes dry to the output and, through a per-drum send, into a long dense reverb.
 * A gate on the reverb's output opens on each hit, holds, and closes: the tail is cut off
 * instead of dying away. The display draws it: the tail as it would have rung (dots), what
 * the gate lets through (solid), and the gate itself (a line).
 *
 *   touch keys 1-8      kick, snare, clap, rim, low tom, mid tom, high tom, hat
 *   touch keys 9-16     chord stabs in A minor (held: they sustain)
 *   CUTOFF, RESONANCE   the analog filter, once moved
 *   hold FILTER         REVERB page: left knob decay, right knob damp, SELECT turn mix
 *   hold AMP            GATE page:   left knob hold, right knob release, SELECT turn depth
 *                         + key 1-3: shape (FLAT, NONLIN, REVERSE); key 4: hold locked to tempo
 *   tap ARP             beat on / off;  hold ARP + key 1-4: pick the beat
 *   tap OSC             gate key: HIT (each hit opens it) or FOLLOW (the send level does)
 *   SELECT turn         tempo
 *   SELECT press        gate on / off, to hear the plain reverb
 *   hold SETTINGS + press SELECT   save everything
 *
 * Chain: drums + stabs -> dry
 *                      -> send -> reverb (16 kHz) -> gate -> mix -> + dry -> DAC -> analog filter */
#include "jt4000.h"
#include "jt_dsp.h"

#define SR ((float)JT_SAMPLE_RATE)
#define FX_SR (SR * 0.5f)
#define STEPS 32                                    /* the beats are two bars of sixteenths */
#define STABS 6                                     /* two chords of three notes ring at once */
#define COLS 128                                    /* display history: one column every 8 ms */
#define STORE_AT 0x0600
#define STORE_TAG JT_TAG('G', 'H', 'S', '1')

enum { KICK, SNARE, CLAP, RIM, TOM_L, TOM_M, TOM_H, HAT, DRUMS };
enum { KEY_HIT, KEY_FOLLOW };
static const float SEND[DRUMS] = {0.12f, 1.0f, 0.9f, 0.55f, 1.0f, 1.0f, 1.0f, 0.0f};
static const char *const DRUM_NAME[DRUMS] = {"KICK", "SNARE", "CLAP", "RIM", "LOW TOM", "MID TOM", "HIGH TOM", "HAT"};
static const float DIVISION[] = {0.5f, 1.0f, 2.0f, 3.0f, 4.0f, 6.0f, 8.0f};   /* sixteenths */
static const char *const DIVISION_NAME[] = {"1/32", "1/16", "1/8", "3/16", "1/4", "3/8", "1/2"};
#define DIVISIONS ((int)(sizeof DIVISION / sizeof DIVISION[0]))
static const char *const SHAPE_NAME[JT_GATE_SHAPES] = {"FLAT", "NONLIN", "REVERSE"};

/* Chords for keys 9-16, as semitones above A2. */
static const int8_t CHORD[8][3] = {
    {12, 15, 19}, {15, 19, 22}, {17, 20, 24}, {19, 22, 26}, {20, 24, 27}, {22, 26, 29}, {24, 27, 31}, {19, 23, 26},
};

/* The beats: one string per drum, a character per sixteenth. x = hit, X = accent. */
#define BEATS 4
static const char *const BEAT_NAME[BEATS] = {"POP", "HALF", "ELECTRO", "TOMS"};
static const char *const BEAT[BEATS][DRUMS] = {
    {"x.......x.x.....x.......x.x.....",  /* POP: two bars, a tom run at the end */
     "....X.......X.......X...........", "", "",
     "..............................XX", "............................XX..", "..........................XX....",
     "x.x.x.x.x.x.x.x.x.x.x.x.x.x....."},
    {"x.........x.....x.........x..x..",  /* HALF: half time, the snare on three */
     "........X...............X.......", "", "...............x...............x", "", "", "",
     "x.x.x.x.x.x.x.x.x.x.x.x.x.x.x.x."},
    {"x..x..x...x.....x..x..x...x..x..",  /* ELECTRO: claps and rims */
     "", "....X.......X.......X.......X...", "......x..x.........x....x..x....", "", "", "",
     "..x...x...x...x...x...x...x...x."},
    {"x.......x.......x.......x.......",  /* TOMS: a tom answer in every bar */
     "....X.........X.....X...........", "", "",
     "...........x.x.............XxXx.", ".........x.x............XxXx....", "........x...............X.......",
     "x...x...x...x...x...x...x...x..."},
};

/* ---- settings: everything here is saved ---- */
static struct {
    float decay, damp, mix, hold, release, depth, cutoff, resonance;   /* 0..1 */
    uint8_t shape, sync, key, beat, bpm, pad[3];
} S = {.decay = 0.85f, .damp = 0.35f, .mix = 0.6f, .hold = 0.62f, .release = 0.45f, .depth = 1.0f,
       .cutoff = 1.0f, .resonance = 0.0f, .shape = JT_GATE_FLAT, .beat = 0, .bpm = 112};

/* ---- sound: read by the audio interrupt ---- */
static jt_reverb_t reverb;
static jt_gate_t gate;
static volatile float wet_gain, step_samples;
static volatile bool playing = true, gate_on = true;
static volatile uint32_t audio_blocks;
static volatile uint8_t fired;                      /* bit per drum: it just played (for the lights) */

/* display history, written by the interrupt */
static volatile uint8_t col_pre[COLS], col_post[COLS], col_gain[COLS];
static volatile uint8_t col_w;

static float fall(float seconds, float rate) { return jt_exp2(-10.0f / (seconds * rate)); }  /* 60 dB in that time */

static struct { float ph, bend, amp, click; } kick;
static struct { float ph, noise, tone, last; } snare;
static struct { float e, level; int t; jt_svf_t bp; } clap;
static struct { float ph1, ph2, amp; } rim;
static struct { float ph, hz, bend, amp; } tom[3];
static struct { float amp, last, last2, m1, m2; } hat;
static struct {
    jt_osc_t a, b;
    jt_env_t env;
    float lp;
    uint32_t age;
    int8_t key;                                     /* the touch key holding it, -1 when let go */
} stab[STABS];
static uint32_t stab_clock;
static struct { float left; int step; } seq = {.step = -1};

static float kick_fall, kick_amp_fall, snare_fall, snare_snap, clap_fast, clap_slow, rim_fall, tom_fall, tom_bend, hat_fall;

static void open_gate(float send) {
    if (S.key == KEY_HIT && send >= 0.5f) jt_gate_trigger(&gate);
}

/* Start a drum: from the interrupt, or with interrupts off. */
static void hit(int drum, float level) {
    switch (drum) {
    case KICK:  kick.amp = level; kick.bend = 1.0f; kick.ph = 0.0f; kick.click = level; break;
    case SNARE: snare.noise = snare.tone = level; snare.ph = 0.0f; break;
    case CLAP:  clap.level = clap.e = level; clap.t = 0; break;
    case RIM:   rim.amp = level; rim.ph1 = rim.ph2 = 0.0f; break;
    case HAT:   hat.amp = level; break;
    default:    tom[drum - TOM_L].amp = level; tom[drum - TOM_L].bend = 1.0f; tom[drum - TOM_L].ph = 0.0f;
    }
    open_gate(SEND[drum]);
    fired |= (uint8_t)(1u << drum);
}

static void chord_on(int key) {
    for (int n = 0; n < 3; n++) {
        int best = 0;
        float score, best_score = 1e9f;
        for (int i = 0; i < STABS; i++) {           /* a silent voice, else a released one, else the oldest */
            if (stab[i].env.stage == 0) score = -1.0f;
            else if (stab[i].key < 0) score = stab[i].env.level;
            else score = 2.0f + (float)stab[i].age * 1e-6f;
            if (score < best_score) { best_score = score; best = i; }
        }
        float hz = jt_note_hz(45.0f + (float)CHORD[key][n]);
        jt_osc_hz(&stab[best].a, hz * 1.004f, SR);
        jt_osc_hz(&stab[best].b, hz * 0.996f, SR);
        stab[best].key = (int8_t)key;
        stab[best].age = ++stab_clock;
        jt_env_gate(&stab[best].env, true);
    }
    open_gate(0.6f);
}

static void chord_off(int key) {
    for (int i = 0; i < STABS; i++)
        if (stab[i].key == key) { stab[i].key = -1; jt_env_gate(&stab[i].env, false); }
}

static void next_step(void) {
    seq.step = (seq.step + 1) % STEPS;
    seq.left += step_samples;
    for (int d = 0; d < DRUMS; d++) {
        const char *s = BEAT[S.beat][d];
        int len = 0;
        while (s[len]) len++;
        if (seq.step < len && s[seq.step] != '.') hit(d, s[seq.step] == 'X' ? 1.0f : 0.75f);
    }
}

static void render(int16_t *out, int n) {
    static float wet_now, wet_prev, half_send, pre_peak, post_peak, gain_min = 1.0f;
    static int alt, blocks_in_col;
    audio_blocks++;
    float depth = gate_on ? gate.depth : 0.0f, saved_depth = gate.depth, wg = wet_gain;

    for (int i = 0; i < n; i++) {
        if (playing && (seq.left -= 1.0f) <= 0.0f) next_step();
        float white = jt_rand();

        /* kick: a sine that drops in pitch, with a click */
        kick.bend *= kick_fall;
        kick.ph += 52.0f * (1.0f + 5.0f * kick.bend) * (1.0f / SR);
        if (kick.ph >= 1.0f) kick.ph -= 1.0f;
        float k = jt_softclip(jt_sin(kick.ph) * kick.amp * 1.8f) + white * kick.click * 0.3f;
        kick.amp *= kick_amp_fall;
        kick.click *= 0.98f;
        if (kick.amp < 1e-4f) kick.amp = 0.0f;

        /* snare: bright noise and a short tone */
        snare.ph += 185.0f * (1.0f + 0.5f * snare.tone) * (1.0f / SR);
        if (snare.ph >= 1.0f) snare.ph -= 1.0f;
        float sn = (white - 0.6f * snare.last) * snare.noise * 0.8f + jt_sin(snare.ph) * snare.tone * 0.7f;
        snare.last = white;
        snare.noise *= snare_fall;
        snare.tone *= snare_snap;

        /* clap: three quick bursts of band-passed noise, then a tail */
        if (clap.level > 0.0f) {
            if (clap.t == 320 || clap.t == 640) clap.e = clap.level;
            else if (clap.t == 960) clap.e = clap.level * 0.8f;
            clap.e *= clap.t < 960 ? clap_fast : clap_slow;
            clap.t++;
            if (clap.e < 1e-4f && clap.t > 960) clap.level = 0.0f;
        }
        jt_svf_next(&clap.bp, white);
        float cl = clap.bp.band * clap.e * 2.2f;

        /* rim: two short tones and a tick */
        rim.ph1 += 1720.0f / SR; if (rim.ph1 >= 1.0f) rim.ph1 -= 1.0f;
        rim.ph2 += 497.0f / SR;  if (rim.ph2 >= 1.0f) rim.ph2 -= 1.0f;
        float ri = (0.6f * jt_sin(rim.ph1) + 0.5f * jt_sin(rim.ph2) + 0.3f * white) * rim.amp;
        rim.amp *= rim_fall;

        /* toms: sines that drop a little in pitch */
        float to = 0.0f;
        for (int t = 0; t < 3; t++) {
            if (tom[t].amp < 1e-4f) continue;
            tom[t].bend *= tom_bend;
            tom[t].ph += tom[t].hz * (1.0f + 0.7f * tom[t].bend) * (1.0f / SR);
            if (tom[t].ph >= 1.0f) tom[t].ph -= 1.0f;
            float a = tom[t].amp;
            to += jt_sin(tom[t].ph) * a + white * a * a * a * 0.25f;
            tom[t].amp *= tom_fall;
        }

        /* hat: two clashing square waves and noise, the low end taken out twice */
        hat.m1 += 5417.0f / SR; if (hat.m1 >= 1.0f) hat.m1 -= 1.0f;
        hat.m2 += 8161.0f / SR; if (hat.m2 >= 1.0f) hat.m2 -= 1.0f;
        float src = 0.5f * white + ((hat.m1 < 0.5f) == (hat.m2 < 0.5f) ? 0.35f : -0.35f);
        float h1 = src - hat.last, h2 = h1 - hat.last2;
        hat.last = src;
        hat.last2 = h1;
        float hh = h2 * hat.amp * 0.5f;
        hat.amp *= hat_fall;

        /* stabs: two detuned saws through a lowpass the envelope opens */
        float st = 0.0f;
        for (int v = 0; v < STABS; v++) {
            float e = jt_env_next(&stab[v].env);
            if (stab[v].env.stage == 0) continue;
            float w = 0.5f * (jt_osc_next(&stab[v].a) + jt_osc_next(&stab[v].b));
            stab[v].lp += (w - stab[v].lp) * (0.04f + 0.5f * e);
            st += stab[v].lp * e;
        }
        st *= 0.3f;

        float dry = 0.75f * k + 0.6f * sn + 0.55f * cl + 0.45f * ri + 0.6f * to + 0.25f * hh + st;
        float send = SEND[KICK] * k + SEND[SNARE] * sn + SEND[CLAP] * cl + SEND[RIM] * ri + SEND[TOM_L] * to + 0.6f * st;

        float y;
        if (alt ^= 1) {                             /* the reverb and gate run on every second sample */
            half_send = send;
            y = dry + 0.5f * (wet_prev + wet_now);
        } else {
            wet_prev = wet_now;
            float in = 0.5f * (half_send + send);
            float pre = jt_reverb_next(&reverb, in);
            gate.depth = depth;
            float post = jt_gate_next(&gate, in, pre);
            gate.depth = saved_depth;
            wet_now = post * wg;
            y = dry + wet_prev;
            float ap = pre < 0.0f ? -pre : pre, bp = post < 0.0f ? -post : post;
            if (ap > pre_peak) pre_peak = ap;
            if (bp > post_peak) post_peak = bp;
            float g = 1.0f - depth * (1.0f - gate.env);
            if (g < gain_min) gain_min = g;
        }
        out[i] = (int16_t)(jt_softclip(y * 0.6f) * 30000.0f);
    }

    if (++blocks_in_col >= 4) {                     /* one column of the picture every 8 ms */
        blocks_in_col = 0;
        float a = jt_sqrt(pre_peak * 2.5f), b = jt_sqrt(post_peak * 2.5f);
        uint8_t w = col_w;
        col_pre[w] = (uint8_t)(a > 1.0f ? 30 : a * 30.0f);
        col_post[w] = (uint8_t)(b > 1.0f ? 30 : b * 30.0f);
        col_gain[w] = (uint8_t)(gain_min * 30.0f);
        col_w = (uint8_t)((w + 1) % COLS);
        pre_peak = post_peak = 0.0f;
        gain_min = 1.0f;
    }
}

/* ---- settings to sound ---- */
static float hold_seconds(void) {
    if (S.sync) {
        int d = (int)(S.hold * ((float)DIVISIONS - 0.01f));
        return DIVISION[d] * step_samples / SR;
    }
    return 0.02f * jt_exp2(S.hold * 5.3f);          /* 20 ms .. 790 ms */
}
static float release_seconds(void) { return 0.002f * jt_exp2(S.release * 7.6f); }   /* 2 ms .. 390 ms */

static void apply(void) {
    step_samples = SR * 60.0f / ((float)S.bpm * 4.0f);
    reverb.decay = 0.3f + 0.7f * S.decay;
    reverb.damp = S.damp;
    wet_gain = 1.8f * S.mix;
    gate.hold = hold_seconds();
    gate.release = release_seconds();
    gate.depth = S.depth;
    gate.shape = S.shape;
    gate.threshold = S.key == KEY_FOLLOW ? 0.04f : 0.0f;
    jt_gate_set(&gate, FX_SR);
}

static void init_sound(void) {
    kick_fall = fall(0.035f, SR);
    kick_amp_fall = fall(0.45f, SR);
    snare_fall = fall(0.2f, SR);
    snare_snap = fall(0.07f, SR);
    clap_fast = fall(0.012f, SR);
    clap_slow = fall(0.18f, SR);
    rim_fall = fall(0.03f, SR);
    tom_fall = fall(0.5f, SR);
    tom_bend = fall(0.08f, SR);
    hat_fall = fall(0.045f, SR);
    tom[0].hz = 92.0f;
    tom[1].hz = 128.0f;
    tom[2].hz = 176.0f;
    jt_svf_set(&clap.bp, 1150.0f, 0.35f, SR);
    for (int i = 0; i < STABS; i++) {
        stab[i].a.wave = stab[i].b.wave = JT_WAVE_SAW;
        stab[i].key = -1;
        jt_env_set(&stab[i].env, SR, 2.0f, 350.0f, 0.3f, 180.0f);
    }
    apply();
}

/* ---- display ---- */
static char msg[17];
static uint32_t msg_until;

static void say(const char *a, const char *b, uint32_t now) {
    int i = 0;
    while (*a && i < 16) msg[i++] = *a++;
    if (b) { if (i < 16) msg[i++] = ' '; while (*b && i < 16) msg[i++] = *b++; }
    msg[i] = 0;
    msg_until = now + 1200;
}

static void number(char *out, int v) {
    char t[6];
    int n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v && n < 5);
    while (n) *out++ = t[--n];
    *out = 0;
}

static void bar(int y, const char *label, float v) {
    jt_oled_text(0, y, label);
    for (int x = 48; x < 128; x++) { jt_oled_pixel(x, y + 1, true); jt_oled_pixel(x, y + 6, true); }
    jt_oled_line(48, y + 1, 48, y + 6, true);
    jt_oled_line(127, y + 1, 127, y + 6, true);
    int w = (int)(v * 78.0f);
    for (int x = 49; x < 49 + w; x++) jt_oled_line(x, y + 2, x, y + 5, true);
}

static void draw_tail(void) {
    uint8_t w = col_w;
    for (int x = 0; x < COLS; x++) {
        int c = (w + x) % COLS;
        int pre = col_pre[c], post = col_post[c], g = col_gain[c];
        if (post) jt_oled_line(x, 31, x, 31 - post, true);                  /* what passes */
        if (pre > post && (x & 1)) jt_oled_pixel(x, 31 - pre, true);       /* what the gate cut */
        if (!(x & 3) || (x & 3) == 1) jt_oled_pixel(x, 31 - g, true);      /* the gate, dashed */
    }
}

static void draw_reverb_page(void) {
    bar(0, "DECAY", S.decay);
    bar(8, "DAMP", S.damp);
    bar(16, "MIX", S.mix);
    jt_oled_text(0, 24, "REVERB");
}

static void draw_gate_page(void) {
    char t[17];
    if (S.sync) {
        jt_oled_text(0, 0, "HOLD");
        jt_oled_text(48, 0, DIVISION_NAME[(int)(S.hold * ((float)DIVISIONS - 0.01f))]);
        jt_oled_text(88, 0, "SYNC");
    } else {
        bar(0, "HOLD", S.hold);
    }
    bar(8, "REL", S.release);
    bar(16, "DEPTH", S.depth);
    jt_oled_text(0, 24, "GATE");
    jt_oled_text(48, 24, SHAPE_NAME[S.shape]);
    number(t, (int)(hold_seconds() * 1000.0f + 0.5f));
    int len = 0;
    while (t[len]) len++;
    t[len++] = 'm'; t[len++] = 's'; t[len] = 0;
    jt_oled_text(128 - 8 * len, 24, t);
}

static void draw_beat_page(void) {
    char t[17];
    jt_oled_text(0, 0, "BEAT");
    for (int b = 0; b < BEATS; b++) {
        int x = (b & 1) * 64, y = 8 + (b >> 1) * 8;
        t[0] = (char)('1' + b);
        t[1] = 0;
        jt_oled_text(x, y, t);
        jt_oled_text(x + 12, y, BEAT_NAME[b]);
        if (b == S.beat) for (int i = x; i < x + 8; i++) jt_oled_pixel(i, y + 7, true);
    }
    number(t, S.bpm);
    jt_oled_text(0, 24, t);
    jt_oled_text(32, 24, "BPM");
    jt_oled_text(72, 24, playing ? "PLAYING" : "STOPPED");
}

/* ---- inputs ---- */
enum { B_OSC = 1, B_LFO = 2, B_FILTER = 4, B_AMP = 8, B_ARP = 16, B_SETTINGS = 32, B_SELECT = 64 };

static uint8_t buttons(void) {
    uint8_t k = jt_keys_raw(0), b = 0;
    if (jt_button_osc()) b |= B_OSC;
    if (k & JT_KEY_LFO) b |= B_LFO;
    if (k & JT_KEY_FILTER) b |= B_FILTER;
    if (k & JT_KEY_AMP) b |= B_AMP;
    if (k & JT_KEY_ARP) b |= B_ARP;
    if (jt_button_settings()) b |= B_SETTINGS;
    if (k & JT_KEY_SELECT) b |= B_SELECT;
    return b;
}

static void lights(uint8_t held) {
    uint8_t l = 0;
    if (S.key == KEY_FOLLOW) l |= JT_LED_OSC;
    if (held & B_FILTER) l |= JT_LED_FILTER;
    if (held & B_AMP) l |= JT_LED_AMP;
    if (playing) l |= JT_LED_ARP;
    if (fired & ((1u << SNARE) | (1u << CLAP) | (1u << TOM_L) | (1u << TOM_M) | (1u << TOM_H))) l |= JT_LED_LFO;
    if (!gate_on) l |= JT_LED_SETTINGS;
    jt_leds(l);
}

int main(void) {
    uint8_t raw_last = 0, held = 0, ev[4];
    uint16_t key_last = 0, keys = 0, sounding = 0;
    int quiet = 0, context = -1, anchor[2] = {0, 0}, owns[2] = {0, 0};
    bool arp_used = false;
    int32_t enc_last;

    jt_init();
    jt_store_load(STORE_AT, STORE_TAG, &S, sizeof S);
    if (S.beat >= BEATS) S.beat = 0;
    if (S.shape >= JT_GATE_SHAPES) S.shape = JT_GATE_FLAT;
    if (S.bpm < 60 || S.bpm > 180) S.bpm = 112;
    init_sound();
    jt_audio_init(render);
    jt_usb_init();

    for (int i = 0; i < 4; i++) { raw_last = buttons(); jt_delay_ms(8); }   /* the first readings can be wrong */
    held = raw_last;
    enc_last = jt_encoder();

    for (;;) {
        jt_delay_ms(8);
        uint32_t now = audio_blocks * 2;

        /* buttons: believed when two readings agree */
        uint8_t raw = buttons(), pressed = 0, released = 0;
        if (raw == raw_last) { pressed = (uint8_t)(raw & ~held); released = (uint8_t)(held & ~raw); held = raw; }
        raw_last = raw;

        /* which settings the knobs and SELECT reach right now */
        int ctx = held & B_FILTER ? 1 : held & B_AMP ? 2 : 0;
        if (ctx != context) {
            context = ctx;
            anchor[0] = jt_pot(JT_ADC_CUTOFF);
            anchor[1] = jt_pot(JT_ADC_RESONANCE);
            owns[0] = owns[1] = 0;
        }

        if (pressed & B_ARP) arp_used = false;
        if ((released & B_ARP) && !arp_used) {
            playing = !playing;
            if (playing) { seq.step = -1; seq.left = 0.0f; }
            say("BEAT", playing ? "ON" : "OFF", now);
        }
        if (pressed & B_OSC) {
            S.key = S.key == KEY_HIT ? KEY_FOLLOW : KEY_HIT;
            apply();
            say("GATE KEY", S.key == KEY_HIT ? "HIT" : "FOLLOW", now);
        }
        if (pressed & B_SELECT) {
            if (held & B_SETTINGS) {
                say(jt_store_save(STORE_AT, STORE_TAG, &S, sizeof S) ? "SAVED" : "SAVE FAILED", 0, now);
            } else {
                gate_on = !gate_on;
                say("GATE", gate_on ? "ON" : "OFF", now);
            }
        }

        /* SELECT turn: mix, depth or tempo */
        int steps = (jt_encoder() - enc_last) / 8;
        if (steps) {
            enc_last += steps * 8;
            float d = (float)steps * 0.02f;
            if (ctx == 1) { S.mix += d; S.mix = S.mix < 0.0f ? 0.0f : S.mix > 1.0f ? 1.0f : S.mix; }
            else if (ctx == 2) { S.depth += d; S.depth = S.depth < 0.0f ? 0.0f : S.depth > 1.0f ? 1.0f : S.depth; }
            else {
                int b = S.bpm + steps;
                S.bpm = (uint8_t)(b < 60 ? 60 : b > 180 ? 180 : b);
                char t[6];
                number(t, S.bpm);
                say(t, "BPM", now);
            }
            if (held & B_ARP) arp_used = true;
            apply();
        }

        /* knobs: each takes over once moved, after every page change */
        float *target[3][2] = {{&S.cutoff, &S.resonance}, {&S.decay, &S.damp}, {&S.hold, &S.release}};
        bool changed = false;
        for (int i = 0; i < 2; i++) {
            int r = jt_pot(i == 0 ? JT_ADC_CUTOFF : JT_ADC_RESONANCE), d = r - anchor[i];
            if (!owns[i] && (d > 90 || d < -90)) owns[i] = 1;
            if (!owns[i]) continue;
            float v = r >= 4000 ? 1.0f : (float)r * (1.0f / 4000.0f), *p = target[ctx][i];
            if (v - *p > 0.004f || *p - v > 0.004f) { *p = v; changed = true; }
        }
        if (changed) apply();
        jt_filter((uint16_t)(S.cutoff * 1000.0f), (uint16_t)(S.resonance * 1000.0f));

        /* touch keys: two agreeing readings to press, three empty ones to let go */
        uint16_t bits = jt_keyboard();
        if (bits && bits == key_last) { keys = bits; quiet = 0; }
        else if (!bits && ++quiet >= 3) keys = 0;
        key_last = bits;
        for (int k = 0; k < JT_KEYBOARD_KEYS; k++) {
            uint16_t b = JT_KEYBOARD_BIT(k);
            bool down = (keys & b) && !(sounding & b), up = !(keys & b) && (sounding & b);
            if (down && (held & B_AMP)) {                       /* gate shape and tempo lock */
                if (k < 3) { S.shape = (uint8_t)k; say("SHAPE", SHAPE_NAME[k], now); }
                else if (k == 3) { S.sync = !S.sync; say("HOLD", S.sync ? "SYNC" : "FREE", now); }
                apply();
            } else if (down && (held & B_ARP)) {                /* pick the beat */
                if (k < BEATS) {
                    jt_irq_off();
                    S.beat = (uint8_t)k;
                    jt_irq_on();
                    say("BEAT", BEAT_NAME[k], now);
                }
                arp_used = true;
            } else if (down) {
                jt_irq_off();
                if (k < DRUMS) hit(k, 0.9f); else chord_on(k - DRUMS);
                jt_irq_on();
                if (k < DRUMS) say(DRUM_NAME[k], 0, now);
            }
            if (up && k >= DRUMS) { jt_irq_off(); chord_off(k - DRUMS); jt_irq_on(); }
        }
        sounding = keys;

        /* USB MIDI (and the JT-4000M's socket): General MIDI drum notes, anything else a stab */
        while (jt_midi_get(ev)) {
            int kind = ev[0] & 0x0F, note = ev[2];
            if (kind != 9 || !ev[3]) continue;
            float level = 0.3f + 0.7f * (float)ev[3] / 127.0f;
            int drum = note == 35 || note == 36 ? KICK : note == 38 || note == 40 ? SNARE : note == 39 ? CLAP
                     : note == 37 ? RIM : note == 41 || note == 43 ? TOM_L : note == 45 || note == 47 ? TOM_M
                     : note == 48 || note == 50 ? TOM_H : note == 42 || note == 44 || note == 46 ? HAT : -1;
            jt_irq_off();
            if (drum >= 0) hit(drum, level);
            else chord_on(note % 8);
            jt_irq_on();
            if (drum < 0) { jt_irq_off(); chord_off(note % 8); jt_irq_on(); }   /* a stab: no note-off tracking */
        }

        /* picture */
        jt_oled_clear();
        if (ctx == 1) draw_reverb_page();
        else if (ctx == 2) draw_gate_page();
        else if (held & B_ARP) draw_beat_page();
        else {
            draw_tail();
            if (now < msg_until) {
                int len = 0;
                while (msg[len]) len++;
                for (int y = 0; y < 9; y++) for (int x = 0; x < len * 8 + 2; x++) jt_oled_pixel(x, y, false);
                jt_oled_text(1, 0, msg);
            }
        }
        jt_oled_flush();
        lights(held);
        fired = 0;
    }
}
