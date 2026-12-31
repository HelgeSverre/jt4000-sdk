/* Acid: a bassline machine in the manner of the TB-303, with a kick and a hat to play against.
 *
 * One bass line, 16 steps on the 16 keys. The six buttons choose which part of a step the
 * keys edit:
 *
 *   NOTE (OSC)      touch: a note here or not.  Hold the step and turn SELECT: its pitch
 *   ACCENT (LFO)    touch: accent on / off
 *   SLIDE (FILTER)  touch: slide into the next note on / off
 *   OCTAVE (AMP)    touch: normal, up, down
 *   KICK (ARP)      touch: a kick here or not.  Hold and turn: soft, normal, accent
 *   HAT (SETTINGS)  touch: a hat here or not.   Hold and turn: soft, normal, open
 *
 *   knobs              CUTOFF and RESONANCE of the bass filter
 *   hold a button and  turn a knob: OSC tune, wave.  LFO env mod, decay.  FILTER accent, slide time.
 *                      AMP drive, echo.  ARP kick tune, length.  SETTINGS hat tone, length.
 *                      turn SELECT: right changes that part of the line at random, left undoes it
 *                      hold SELECT for a second: clear that part
 *   hold OSC and       touch a key: one of 16 bass sounds
 *   hold AMP and       touch a key: transpose the line; the C key plays it as written
 *   hold SETTINGS and  touch a key: the MIDI channel, 1 to 16; the same key again: every channel
 *   SELECT             tap: play / stop.   Turn: tempo.
 *   hold SELECT and    touch a key: go to that pattern at the end of the bar
 *                      turn: swing
 *                      press FILTER: analog filter / digital filter.  ARP, SETTINGS: mute kick, hat
 *                      press OSC: copy this pattern.  Hold LFO for a second: paste it over this
 *                      one, or over the pattern just chosen
 *                      hold AMP for a second: save every pattern and setting
 *   switch on holding SELECT alone, keep holding for 2 s: factory patterns and settings, saved
 *
 * Each pattern has its own bass sound: the knobs, CCs and OSC + key change the sound of the
 * pattern playing, and going to another pattern brings its sound with it.
 *
 * MIDI in, over USB and the JT-4000M's socket:
 *   clock   while it arrives acid follows it: start, stop, continue, song position, a step
 *           every 6 ticks. SELECT tap then makes acid quiet, and brings it back at the
 *           master's place in the bar. Under a clock that sends no start, SELECT tap starts
 *           acid at the next tick, and stops it. Half a second without a tick stops acid and
 *           gives the tempo back to SELECT.
 *   start, stop, continue with no clock: play and stop at acid's own tempo
 *   notes   on the MIDI channel: transpose the line and stay transposed; middle C (60) plays
 *           it as written
 *   CC      on the MIDI channel: 74 cutoff, 71 resonance, 47 env mod, 86 decay, 16 accent,
 *           5 slide time. A knob whose setting a CC moved waits until it is moved again.
 *
 * Two filters: a digital diode ladder like the 303's (ladder.h), with the envelope applied
 * 2000 times a second, or
 * the synth's own analog filter, driven by the same envelope (everything passes through
 * it then, drums included).
 */
#include "jt4000.h"
#include "jt_dsp.h"
#include "ladder.h"

enum { NOTE, ACC, SLD, OCT, KICK, HAT, LAYERS };
#define STEPS 16
#define PATTERNS 16
#define SR ((float)JT_SAMPLE_RATE)
#define TAPE 8192                           /* 0.51 s of echo at 16 kHz */

/* a step of the line */
#define GATE 0x10                           /* flags: a note sounds here */
#define ACCENT 0x20
#define SLIDE 0x40
#define UP 0x01                             /* octave: up, down */
#define DOWN 0x02
typedef struct { uint8_t note, flags, octave, kick, hat; } step_t;     /* note 0..12 semitones above C */
static step_t pat[PATTERNS][STEPS];

/* ---- factory lines: pitch letter per step (c d e f g a b, upper case = sharp, C' = top C as 'x',
 *      . = rest), then accents, slides and octaves as marks under the same steps ---- */
static const struct { const char *note, *accent, *slide, *octave, *kick, *hat; } FACTORY[] = {
    {"cc.cDc.ccGc.Acd.", "..x...x..x....x.", "....x....x......", "..^....^..^.....", "x...x...x...x...", "..x...x...x...X."},
    {"c.cc.Dcc.cgc.fDc", "x.....x...x....x", "...x.....x..x...", ".^..v......^....", "x...x...x...x...", "oxoxoxoXoxoxoxoX"},
    {"aaaa.aga.aaC.aea", "...x....x..x....", "..x...x......x..", "....^......^..v.", "x...x...x...x.o.", "..X...X...X...X."},
    {"c.D.f.c.c.A.g.D.", "x.......x.x.....", "..x.......x...x.", "......^.....v...", "x..x..x...x..x..", "x.x.x.x.x.x.x.xX"},
    {"ccccDDffggffDDcc", "x...x...x...x...", ".x.x.x.x.x.x.x.x", "........^^......", "x...x...x...x...", "..x...x...x...x."},
    {"e.eE.eb.e.ed.egA", "..x....x...x...x", "...x......x...x.", ".^....v...^.....", "x.....x...x.....", "x.o.x.o.x.o.x.oX"},
    {"f.ff.fGf.fCf.fDf", "x..x..x..x..x..x", ".....x.....x....", "..^.....^.....v.", "x...x...x...x...", "oxoXoxoXoxoXoxoX"},
    {"d.d.d.dd.d.dFdad", "......x.....x.x.", "......x.......x.", "..v...^...v.....", "x...x...x...x..x", "..x...x...x.X.x."},
};

static void factory(void) {
    static const char LETTERS[] = "cCdDefFgGaAbx";
    for (unsigned p = 0; p < sizeof FACTORY / sizeof FACTORY[0]; p++)
        for (int s = 0; s < STEPS; s++) {
            step_t *st = &pat[p][s];
            for (int i = 0; i < 13; i++)
                if (FACTORY[p].note[s] == LETTERS[i]) { st->note = (uint8_t)i; st->flags = GATE; }
            if (FACTORY[p].accent[s] == 'x') st->flags |= ACCENT;
            if (FACTORY[p].slide[s] == 'x') st->flags |= SLIDE;
            st->octave = FACTORY[p].octave[s] == '^' ? UP : FACTORY[p].octave[s] == 'v' ? DOWN : 0;
            char k = FACTORY[p].kick[s], h = FACTORY[p].hat[s];
            st->kick = k == 'o' ? 1 : k == 'x' ? 2 : k == 'X' ? 3 : 0;
            st->hat = h == 'o' ? 1 : h == 'x' ? 2 : h == 'X' ? 3 : 0;
        }
}

/* ---- settings: 0..1 each. The first ten are a bass sound. ---- */
enum { TUNE, WAVE, CUTOFF, RESO, ENVMOD, DECAY, ACCENT_AMT, SLIDE_TIME, DRIVE, ECHO,
       KICK_TUNE, KICK_LEN, HAT_TONE, HAT_LEN, PARAMS };
#define SOUND_PARAMS 10
static volatile float P[PARAMS] = {[KICK_TUNE] = 0.4f, [KICK_LEN] = 0.4f, [HAT_TONE] = 0.5f, [HAT_LEN] = 0.4f};
/* which two settings the knobs turn: with nothing held, then with each button held */
static const uint8_t KNOBS[LAYERS + 1][2] = {{CUTOFF, RESO}, {TUNE, WAVE}, {ENVMOD, DECAY}, {ACCENT_AMT, SLIDE_TIME},
                                             {DRIVE, ECHO}, {KICK_TUNE, KICK_LEN}, {HAT_TONE, HAT_LEN}};
static const char *const KNOB_NAMES[LAYERS][2] = {{"TUNE", "WAVE"}, {"ENV MOD", "DECAY"}, {"ACCENT", "SLIDE TIME"},
                                                  {"DRIVE", "ECHO"}, {"KICK TUNE", "KICK LENGTH"}, {"HAT TONE", "HAT LENGTH"}};

#define SOUNDS 16
static const uint8_t SOUND[SOUNDS][SOUND_PARAMS] = {
    /* tune wave cutoff reso envmod decay accent slide drive echo
     * tune: 128 as written, 0 an octave down, 255 an octave up, 10.6 a semitone (see tuning) */
    {128, 0, 70, 190, 150, 90, 180, 110, 90, 60},           /* 1  the classic: saw, squelchy */
    {128, 255, 60, 200, 160, 70, 190, 110, 100, 60},        /* 2  square, hollow */
    {128, 0, 40, 235, 200, 140, 220, 140, 60, 90},          /* 3  long resonant screams */
    {128, 0, 110, 120, 90, 50, 120, 90, 230, 30},           /* 4  distorted and open */
    {128, 255, 30, 170, 230, 30, 200, 110, 150, 80},        /* 5  short square blips */
    {128, 0, 20, 220, 120, 220, 255, 200, 40, 120},         /* 6  long slow sweeps */
    {0, 0, 90, 150, 130, 100, 160, 110, 180, 40},           /* 7  an octave down, heavy */
    {255, 255, 80, 210, 170, 60, 200, 70, 70, 150},         /* 8  an octave up, echoing */
    {128, 0, 150, 60, 60, 80, 100, 110, 20, 40},            /* 9  mellow, barely filtered */
    {128, 0, 55, 250, 255, 45, 255, 110, 130, 70},          /* 10 everything turned up */
    {128, 255, 100, 100, 110, 170, 140, 240, 200, 50},      /* 11 rubbery slides */
    {128, 0, 30, 140, 255, 15, 180, 60, 255, 20},           /* 12 hard plucks, fuzz */
    {128, 0, 80, 230, 60, 255, 120, 150, 0, 180},           /* 13 long, resonant, clean, wet */
    {96, 255, 45, 180, 190, 110, 230, 130, 160, 70},        /* 14 square growl, three semitones down */
    {128, 0, 200, 180, 40, 100, 255, 110, 110, 60},         /* 15 bright, accents bite */
    {128, 255, 10, 255, 140, 255, 150, 255, 30, 200},       /* 16 resonance all the way up, square */
};

/* Each pattern's bass sound: the ten settings, 0..255, and the sound it started from, shown
 * while OSC is held. P holds the playing pattern's, as floats. */
typedef struct { uint8_t v[SOUND_PARAMS], number; } sound_t;
static sound_t psound[PATTERNS];

static void choose_sound(int p, int n) {
    for (int i = 0; i < SOUND_PARAMS; i++) psound[p].v[i] = SOUND[n][i];
    psound[p].number = (uint8_t)n;
}

/* ---- sound: everything from here to "editing" runs in the audio interrupt ---- */
static volatile uint32_t audio_blocks;
static volatile uint8_t fired;              /* bit 0 bass, 1 accent, 4 kick, 5 hat: for the lights */
static volatile uint8_t mute;               /* bit 4 kick, bit 5 hat */
static volatile bool playing = true, analog;
static volatile bool ext, ext_run;          /* MIDI clock: ticks are arriving; the sequencer runs on them */
static volatile bool ext_sync, ext_mute;    /* the master gave the place in the bar; SELECT made acid quiet */
static volatile int pattern, queued = -1, transpose;
static volatile uint8_t channel;            /* MIDI channel for notes and CCs, 1..16; 0 = every channel */
static volatile float step_samples = 3809.0f, tempo_samples = 3809.0f, swing;   /* step_samples follows the clock */
static volatile uint32_t cc_moved;          /* bit per setting a CC changed, for the main loop's knobs */
#define BIG 1e9f                            /* seq.left while no step is due: under MIDI clock a tick decides */

static void use_sound(int p) {
    for (int i = 0; i < SOUND_PARAMS; i++) P[i] = (float)psound[p].v[i] * (1.0f / 255.0f);
}

/* Change a setting; one of the bass sound's is kept in the playing pattern's sound too.
 * Called by the main loop with interrupts off, and by render. */
static void set_param(int i, float v) {
    P[i] = v;
    if (i < SOUND_PARAMS) psound[pattern].v[i] = (uint8_t)(v * 255.0f + 0.5f);
}

static struct {
    jt_osc_t osc;
    float note, goal;                       /* pitch now and pitch wanted, in semitones */
    float env, env_fall;                    /* the filter envelope, and its fall per sample */
    float vca, amp;                         /* the slow fall of the level, and the level itself */
    float punch, pile;                      /* the accent's push, and what earlier accents left */
    ladder_t ladder;
    float in_last, in_high, out_last, out_high, smooth[4];
    int gate;
    bool tied, accent;
} bass = {.osc = {.wave = JT_WAVE_SAW}};
static struct { float ph, bend, amp, decay; } kick;
static struct { float amp, last, last2, decay; } hat;
static struct { float left; int step; } seq = {.step = -1};
static int16_t tape_buf[TAPE];
static jt_tape_t tape;

/* b0, a1, a2 of the two halves of bass_tone's low-pass; b1 = 2 b0, b2 = b0 */
static const float SMOOTH[6] = {0.0482286f, -1.1630463f, 0.3559607f, 0.0594413f, -1.4334435f, 0.6712087f};

static float fall(float seconds) { return jt_exp2(-10.0f / (seconds * SR)); }  /* per-sample factor: 60 dB in that time */

/* Per-sample factor of the filter envelope. As on the 303, the time is that of a fall to a tenth. */
static float env_fall(float seconds) { return jt_exp2(-3.321928f / (seconds * SR)); }

/* The bass tuning in semitones, -12..12. Within 6 cents of a semitone it is that semitone: a
 * sound's tune byte moves in steps of 9 cents and cannot say "as written" exactly, which left
 * every sound 5 cents sharp and three of them between two notes. */
static float tuning(void) {
    float st = (P[TUNE] - 0.5f) * 24.0f;
    int n = (int)(st + (st < 0.0f ? -0.5f : 0.5f));
    float off = st - (float)n;
    return off > -0.06f && off < 0.06f ? (float)n : st;
}

static void next_step(void) {
    static const float LEVEL[4] = {0.0f, 0.45f, 0.8f, 1.0f};
    seq.step = (seq.step + 1) & (STEPS - 1);
    if (seq.step == 0 && queued >= 0) { pattern = queued; queued = -1; use_sound(pattern); }
    float len = step_samples * (seq.step & 1 ? 1.0f - swing : 1.0f + swing);
    if (ext) seq.left = BIG;                /* under MIDI clock the next step waits for its tick */
    else seq.left += len;
    if (ext && ext_mute) return;            /* quiet under the clock: the place is kept, nothing sounds */
    const step_t *st = &pat[pattern][seq.step];

    if (st->flags & GATE) {
        int note = 36 + transpose + st->note + (st->octave & UP ? 12 : 0) - (st->octave & DOWN ? 12 : 0);
        bass.goal = (float)note + tuning();
        bass.accent = st->flags & ACCENT;
        if (!bass.tied) {                                   /* a new attack: the envelopes start again */
            bass.note = bass.goal;
            bass.env = bass.vca = 1.0f;
        }
        if (bass.accent) bass.pile += (1.0f - bass.pile) * 0.4f;    /* accents in a row pile up */
        bass.tied = st->flags & SLIDE;
        bass.gate = (int)(len * (bass.tied ? 1.4f : 0.55f));
        fired |= bass.accent ? 3 : 1;
    }
    if (st->kick && !(mute & 16)) {
        kick.amp = LEVEL[st->kick & 3];
        kick.bend = 1.0f;
        kick.ph = 0.0f;
        kick.decay = fall(0.06f + 0.6f * P[KICK_LEN]);
        fired |= 16;
    }
    if (st->hat && !(mute & 32)) {
        hat.amp = LEVEL[st->hat & 3];
        hat.decay = fall(st->hat == 3 ? 0.1f + 0.5f * P[HAT_LEN] : 0.015f + 0.1f * P[HAT_LEN]);
        fired |= 32;
    }
}

/* ---- MIDI in. Read here in render, every 2 ms, so the clock keeps its time while the main
 * loop is busy (a save stops it for up to a second). render is the only caller of
 * jt_midi_get: its queue has one reader. ---- */
#define TICKS 25                            /* tick times kept: 24 intervals, one beat */
#define CLOCK_GONE 16000                    /* 0.5 s without a tick: the clock has stopped */
#define START_WAIT 3200                     /* 0.1 s: a start with no tick by then came with no clock */
#define START_KEEP 64000                    /* 2 s: a clock that begins this long after a start is that start's */
static struct {
    uint32_t at[TICKS], last, start_at;
    int n, w, count;
    uint8_t start;                          /* FA or FB that came with no clock, and no stop since; 0 = none */
    bool start_new;                         /* ... and render has not acted on it yet */
} clk;
static const uint8_t CC[][2] = {{74, CUTOFF}, {71, RESO}, {47, ENVMOD}, {86, DECAY}, {16, ACCENT_AMT}, {5, SLIDE_TIME}};

static void quiet(void) {
    bass.gate = 0;
    bass.tied = false;
}
static void silence(void) {
    quiet();
    seq.left = BIG;
}

/* The clock has arrived. Acid stops and waits for a start, unless the start came just before. */
static void follow(uint32_t now) {
    ext = true;
    ext_run = ext_sync = ext_mute = false;
    playing = false;
    silence();
    clk.n = clk.count = 0;
    if (clk.start && now - clk.start_at < START_KEEP) {
        ext_run = ext_sync = true;
        if (clk.start == 0xFA) seq.step = -1;
    }
    clk.start = 0;
    clk.start_new = false;
}

/* One tick, 24 a beat: a 16th-note step every 6. The step length is measured over the last
 * beat of ticks; the gate lengths, slides, echo and the tempo on the display come from it. */
static void tick(uint32_t now) {
    clk.last = now;
    clk.at[clk.w] = now;
    clk.w = (clk.w + 1) % TICKS;
    if (clk.n < TICKS) clk.n++;
    if (clk.n >= 2) {
        float s = (float)(now - clk.at[(clk.w + TICKS - clk.n) % TICKS]) * 6.0f / (float)(clk.n - 1);
        s = s < 1600.0f ? 1600.0f : s > 16000.0f ? 16000.0f : s;                 /* 300 to 30 BPM */
        /* A tick's time is that of the 2 ms block that read it, and a computer's clock wanders
         * by more: once a beat of ticks is in, the measure is smoothed as well. */
        step_samples = clk.n < TICKS ? s : step_samples + (s - step_samples) * 0.1f;
    }
    if (!ext_run) return;
    if (clk.count == 0) {
        if (seq.left < BIG * 0.5f) next_step();             /* a swung step still waiting: play it first */
        /* Swing delays the odd steps by part of a step: ticks fall only on sixths of it. */
        seq.left = (seq.step + 1) & 1 ? swing * step_samples : 0.0f;
    }
    clk.count = (clk.count + 1) % 6;
}

static void midi_in(const uint8_t ev[4], uint32_t now) {
    int kind = ev[0] & 0x0F, s = ev[1], d1 = ev[2], d2 = ev[3];
    if (kind >= 4 && kind <= 7) return;                     /* pieces of SysEx */
    switch (s) {
    case 0xF8:
        if (!ext) follow(now);
        tick(now);
        return;
    case 0xFA:                                              /* start: the first step, at the next tick */
    case 0xFB:                                              /* continue: from where it stopped */
        if (!ext) {                                         /* no clock yet: render waits START_WAIT for one */
            clk.start = (uint8_t)s;
            clk.start_at = now;
            clk.start_new = true;
            return;
        }
        clk.last = now;
        if (s == 0xFA) { seq.step = -1; clk.count = 0; seq.left = BIG; }
        ext_run = ext_sync = true;
        ext_mute = false;
        return;
    case 0xFC:
        clk.start = 0;
        clk.start_new = false;
        if (ext) ext_run = false;
        else playing = false;
        silence();
        return;
    case 0xF2:                                              /* song position in 16ths: the next tick plays it */
        if (ext) {
            seq.step = ((d1 | d2 << 7) + STEPS - 1) & (STEPS - 1);
            clk.count = 0;
            seq.left = BIG;
            ext_sync = true;
        }
        return;
    }
    if (s >= 0xF0 || (channel && (s & 0x0F) != channel - 1)) return;
    if ((s & 0xF0) == 0x90 && d2) {                         /* the 303's transpose: it stays after note off */
        int t = d1 - 60;
        transpose = t < -24 ? -24 : t > 24 ? 24 : t;
    } else if ((s & 0xF0) == 0xB0) {
        for (unsigned i = 0; i < sizeof CC / sizeof CC[0]; i++)
            if (CC[i][0] == d1) {
                set_param(CC[i][1], (float)d2 * (1.0f / 127.0f));
                cc_moved |= 1u << CC[i][1];
            }
    }
}

/* How far the envelope and the accent open the filter now, in octaves. The envelope starts from
 * below the cutoff knob's setting and rises above it, more of both as ENV MOD goes up: the line
 * Open303 fitted to a real 303. */
#define CONTROL 16                          /* samples between two settings of the filter */
static float opening(void) {
    float depth = 0.74f + 3.8f * P[ENVMOD];
    return depth * (bass.env - 0.3f) + bass.punch * (0.7f + bass.pile) * P[ACCENT_AMT] * 1.4f;
}

/* Once every CONTROL samples: pitch and filter. */
static void bass_control(float glide) {
    bass.note += (bass.goal - bass.note) * glide;           /* a slide is even in semitones, not in Hz */
    bass.osc.inc = jt_note_hz(bass.note) * (1.0f / LADDER_RATE);
    if (analog) return;
    float hz = 160.0f * jt_exp2(3.9f * P[CUTOFF] + opening());          /* the knob: 160 Hz to 2.4 kHz */
    ladder_set(&bass.ladder, hz < 60.0f ? 60.0f : hz > 10000.0f ? 10000.0f : hz, P[RESO]);
}

/* One sample of the bass before the level: wave and filter at four times the rate, then two
 * low-passes (11 kHz, a fourth-order Butterworth) to come back down. */
static float bass_tone(void) {
    float y = 0.0f, *z = bass.smooth;
    for (int i = 0; i < LADDER_OVER; i++) {
        float x = jt_osc_next(&bass.osc) * 0.5f;
        bass.in_high = 0.99782f * (bass.in_high + x - bass.in_last);    /* 44 Hz: tilts the wave as the 303 does */
        bass.in_last = x;
        y = analog ? bass.in_high : ladder_next(&bass.ladder, bass.in_high);
        for (int s = 0; s < 4; s += 2) {
            const float *c = &SMOOTH[s ? 3 : 0];
            float v = c[0] * y + z[s];
            z[s] = 2.0f * c[0] * y - c[1] * v + z[s + 1];
            z[s + 1] = c[0] * y - c[2] * v;
            y = v;
        }
    }
    bass.out_high = 0.99527f * (bass.out_high + y - bass.out_last);     /* 24 Hz: no thump from the filter */
    bass.out_last = y;
    return bass.out_high;
}

static void render(int16_t *out, int n) {
    static float wet_now, wet_prev, half_send;
    static int alt;
    static uint32_t now;                    /* samples since power-on */
    audio_blocks++;

    uint8_t ev[4];
    while (jt_midi_get(ev)) midi_in(ev, now);
    if (ext && now - clk.last > CLOCK_GONE) {                /* the clock stopped: so does acid */
        ext = ext_run = ext_sync = ext_mute = playing = false;
        silence();
    }
    if (!ext && clk.start_new && now - clk.start_at >= START_WAIT) {     /* a start and no clock: acid's own tempo */
        clk.start_new = false;
        if (clk.start == 0xFA) seq.step = -1;
        if (clk.start == 0xFA || !playing) seq.left = 0.0f;
        playing = true;
    }
    if (!ext) step_samples = tempo_samples;
    bool run = ext ? ext_run : playing;
    now += (uint32_t)n;

    bass.osc.wave = P[WAVE] < 0.5f ? JT_WAVE_SAW : JT_WAVE_SQUARE;
    float glide = 1.0f - jt_exp2(-10.0f * CONTROL / ((0.03f + 0.25f * P[SLIDE_TIME]) * SR));
    /* an accented note has a short, fixed decay, as in the original circuit */
    bass.env_fall = env_fall(bass.accent ? 0.2f : 0.2f * jt_exp2(3.644f * P[DECAY]));       /* 0.2 to 2.5 s */
    /* resonance takes level from the ladder's output, 14 dB at the top: most of it is given back */
    float drive = (1.0f + 7.0f * P[DRIVE] * P[DRIVE]) * 1.8f * (analog ? 1.0f : 1.0f + 2.6f * P[RESO]);
    float accent = P[ACCENT_AMT], send = P[ECHO];
    float kick_hz = 34.0f + 50.0f * P[KICK_TUNE], hat_tone = P[HAT_TONE];
    /* The echo's length moves only when the tempo has moved by 2 %: under MIDI clock the
     * measured step wanders by a few samples, and every move of the delay is a click. */
    static float echo_step;
    float drift = step_samples - echo_step;
    if (!ext || drift > 0.02f * echo_step || drift < -0.02f * echo_step) echo_step = step_samples;
    float echo = echo_step * 1.5f;
    if (echo > (float)(TAPE - 2)) echo = echo_step;
    if (echo > (float)(TAPE - 2)) echo = (float)(TAPE - 2);

    if (analog) {                           /* the digital filter steps aside */
        float c = P[CUTOFF] + opening() * 0.13f;
        jt_filter((uint16_t)((c > 1.0f ? 1.0f : c < 0.0f ? 0.0f : c) * 1000.0f), (uint16_t)(P[RESO] * 1000.0f));
    }

    for (int i = 0; i < n; i++) {
        if (run) {
            seq.left -= 1.0f;
            if (seq.left <= 0.0f) next_step();
        }
        float white = jt_rand();

        /* bass: the level falls slowly and has some of the filter envelope in it; an accent adds much more */
        if (bass.gate > 0) bass.gate--;
        bass.env *= bass.env_fall;
        bass.vca *= 0.9999746f;                             /* 1.23 s to 1/e */
        bass.pile *= 0.99994f;
        bass.punch += ((bass.accent ? bass.env : 0.0f) - bass.punch) * 0.0021f;             /* 15 ms */
        float level = bass.gate > 0 ? 0.4f * bass.vca + (0.18f + (bass.accent ? 0.9f * accent : 0.0f)) * bass.env : 0.0f;
        bass.amp += (level - bass.amp) * (bass.gate > 0 ? 0.02f : 0.004f);
        if ((i & (CONTROL - 1)) == 0) bass_control(glide);
        float b = jt_softclip(bass_tone() * bass.amp * drive);

        /* kick and hat, as in examples/groove */
        kick.bend *= 0.9985f;
        kick.ph += kick_hz * (1.0f + 4.0f * kick.bend) * (1.0f / SR);
        if (kick.ph >= 1.0f) kick.ph -= 1.0f;
        float kk = jt_softclip(jt_sin(kick.ph) * kick.amp * 1.6f);
        kick.amp *= kick.decay;
        float h1 = white - hat.last, h2 = h1 - hat.last2;
        hat.last = white;
        hat.last2 = h1;
        float h = (h1 + (h2 - h1) * hat_tone) * hat.amp;
        hat.amp *= hat.decay;

        float dry = 0.7f * kk + 0.26f * h + 0.6f * b * (1.0f - 0.4f * (kick.amp > 1.0f ? 1.0f : kick.amp));
        float y;
        if (alt ^= 1) {                                     /* the echo runs on every second sample */
            half_send = b * send;
            y = dry + 0.5f * (wet_prev + wet_now);
        } else {
            wet_prev = wet_now;
            float d = jt_tape_read(&tape, echo);
            jt_tape_write(&tape, 0.5f * (half_send + b * send) + d * 0.5f);
            wet_now = d * 0.7f;
            y = dry + wet_prev;
        }
        out[i] = (int16_t)(jt_softclip(y * 0.8f) * 30000.0f);
    }
}

/* ---- editing ---- */
static struct { uint8_t pattern, step; step_t old; } undo[32];
static int undo_n;

static step_t *edit(int step) {             /* remember a step, then hand it out for changing */
    if (undo_n == 32) { for (int i = 1; i < 32; i++) undo[i - 1] = undo[i]; undo_n--; }
    undo[undo_n].pattern = (uint8_t)pattern;
    undo[undo_n].step = (uint8_t)step;
    undo[undo_n].old = pat[pattern][step];
    undo_n++;
    return &pat[pattern][step];
}

static void revert(void) {
    if (!undo_n) return;
    undo_n--;
    pat[undo[undo_n].pattern][undo[undo_n].step] = undo[undo_n].old;
}

static int dice(int n) { return (int)((jt_rand() + 1.0f) * 0.4999f * (float)n); }   /* 0..n-1 */

static bool has(int layer, const step_t *st) {
    switch (layer) {
    case NOTE: return st->flags & GATE;
    case ACC:  return st->flags & ACCENT;
    case SLD:  return st->flags & SLIDE;
    case OCT:  return st->octave;
    case KICK: return st->kick;
    default:   return st->hat;
    }
}

/* a touch on a step: what it does depends on the layer */
static void toggle(int layer, int step) {
    step_t *st = edit(step);
    switch (layer) {
    case NOTE: st->flags ^= GATE; break;
    case ACC:  st->flags ^= ACCENT; break;
    case SLD:  st->flags ^= SLIDE; break;
    case OCT:  st->octave = st->octave == 0 ? UP : st->octave == UP ? DOWN : 0; break;
    case KICK: st->kick = st->kick ? 0 : 2; break;
    default:   st->hat = st->hat ? 0 : 2;
    }
}

/* one small random change to a layer */
static void evolve(int layer) {
    static const uint8_t NICE[10] = {0, 0, 0, 3, 5, 7, 7, 10, 12, 1};
    int s = dice(STEPS);
    step_t *st = &pat[pattern][s];
    if (layer == NOTE) {
        st = edit(s);
        if (!(st->flags & GATE) || dice(3)) { st->flags |= GATE; st->note = NICE[dice(10)]; }
        else st->flags &= (uint8_t)~GATE;
    } else if (layer == KICK) {
        if ((s & 3) || !st->kick) toggle(layer, s);         /* the four on the floor stays */
    } else if (layer == HAT || (st->flags & GATE)) {
        toggle(layer, s);
    }
}

static void clear(int layer) {
    for (int s = 0; s < STEPS; s++)
        if (has(layer, &pat[pattern][s])) {
            step_t *st = edit(s);
            if (layer == OCT) st->octave = 0;
            else if (layer == KICK) st->kick = 0;
            else if (layer == HAT) st->hat = 0;
            else st->flags &= (uint8_t)~(layer == NOTE ? GATE : layer == ACC ? ACCENT : SLIDE);
        }
}

/* ---- copy, paste, save ---- */
static int bpm = 126;
static step_t clip[STEPS];
static sound_t clip_sound;
static int clip_from = -1;                  /* the pattern copied, or -1 */

static void bytes_copy(void *to, const void *from, int n) {
    uint8_t *d = to;
    const uint8_t *s = from;
    while (n-- > 0) *d++ = *s++;
}
static bool bytes_same(const void *a, const void *b, int n) {
    const uint8_t *x = a, *y = b;
    while (n-- > 0)
        if (*x++ != *y++) return false;
    return true;
}

static void copy_pattern(void) {
    bytes_copy(clip, pat[pattern], sizeof clip);
    bytes_copy(&clip_sound, &psound[pattern], sizeof clip_sound);
    clip_from = pattern;
}

/* Over the pattern just chosen if it has not begun yet (it begins at the end of the bar),
 * else over the playing one: steps and sound. Returns which. */
static int paste_pattern(void) {
    jt_irq_off();
    int to = queued >= 0 ? queued : pattern;
    bytes_copy(pat[to], clip, sizeof clip);
    bytes_copy(&psound[to], &clip_sound, sizeof clip_sound);
    if (to == pattern) use_sound(pattern);
    jt_irq_on();
    int n = 0;                              /* its undo steps no longer apply */
    for (int i = 0; i < undo_n; i++)
        if (undo[i].pattern != to) undo[n++] = undo[i];
    undo_n = n;
    return to;
}

/* Patterns 1 to 8 filled in, 9 to 16 empty, every pattern on sound 1, settings as at first. */
static void reset_all(void) {
    for (int p = 0; p < PATTERNS; p++) {
        for (int s = 0; s < STEPS; s++) pat[p][s] = (step_t){0, 0, 0, 0, 0};
        choose_sound(p, 0);
    }
    factory();
    bpm = 126;
    tempo_samples = SR * 15.0f / (float)bpm;
    swing = 0.0f;
    mute = 0;
    analog = false;
    channel = 0;
    transpose = 0;
    pattern = 0;
    queued = -1;
    P[KICK_TUNE] = 0.4f;
    P[KICK_LEN] = 0.4f;
    P[HAT_TONE] = 0.5f;
    P[HAT_LEN] = 0.4f;
    use_sound(0);
    undo_n = 0;
}

/* One record a pattern, each in its own 64-byte page of the EEPROM: saving one edited pattern
 * rewrites one page, about 50 ms. A step packs into 13 bits: note 4, gate/accent/slide 3,
 * octave 2, kick 2, hat 2. 0x2000 is clear of the other examples' records. */
#define STORE_AT 0x2000
#define SETTINGS_AT (STORE_AT + PATTERNS * 64)
#define SETTINGS_TAG JT_TAG('A', 'C', 'S', '1')
/* `spare` is zero, and is room for later settings: a record of another size does not load, so
 * a field added without it would replace every saved pattern by the factory one. */
typedef struct { uint8_t steps[STEPS][2]; sound_t sound; uint8_t spare[5]; } pattern_rec_t;       /* 48 bytes */
typedef struct { uint8_t bpm, swing, mute, analog, pattern, drums[4], channel, spare[6]; } settings_rec_t;
/* What the next power-on would bring back: the EEPROM's records, and the factory pattern or
 * setting where it has none. A save writes what differs; UNSAVED shows while a pattern does. */
static pattern_rec_t kept[PATTERNS];
static settings_rec_t kept_settings;

static uint32_t pattern_tag(int p) { return JT_TAG('A', 'C', 'P', 'A' + p); }

static void make_record(int p, pattern_rec_t *r) {
    jt_irq_off();                           /* a CC from render might change the sound meanwhile */
    for (int s = 0; s < STEPS; s++) {
        const step_t *st = &pat[p][s];
        unsigned v = st->note | (unsigned)(st->flags >> 4) << 4 | (unsigned)st->octave << 7 |
                     (unsigned)st->kick << 9 | (unsigned)st->hat << 11;
        r->steps[s][0] = (uint8_t)v;
        r->steps[s][1] = (uint8_t)(v >> 8);
    }
    bytes_copy(&r->sound, &psound[p], sizeof r->sound);
    jt_irq_on();
    for (unsigned i = 0; i < sizeof r->spare; i++) r->spare[i] = 0;
}

static void make_settings(settings_rec_t *r) {
    r->bpm = (uint8_t)bpm;
    r->swing = (uint8_t)(swing * 40.0f + 0.5f);             /* steps of 0.025 */
    r->mute = mute;
    r->analog = analog;
    r->pattern = (uint8_t)(queued >= 0 ? queued : pattern);
    for (int i = 0; i < 4; i++) r->drums[i] = (uint8_t)(P[KICK_TUNE + i] * 255.0f + 0.5f);
    r->channel = channel;
    for (unsigned i = 0; i < sizeof r->spare; i++) r->spare[i] = 0;
}

/* At power-on, before the sound starts. A pattern or the settings with no intact record
 * keep what reset_all gave them. */
static void load_all(void) {
    pattern_rec_t r;
    settings_rec_t c;
    for (int p = 0; p < PATTERNS; p++) {
        if (jt_store_load((uint16_t)(STORE_AT + 64 * p), pattern_tag(p), &r, sizeof r)) {
            for (int s = 0; s < STEPS; s++) {
                unsigned v = r.steps[s][0] | (unsigned)r.steps[s][1] << 8;
                step_t *st = &pat[p][s];
                st->note = (uint8_t)((v & 15) > 12 ? 12 : v & 15);
                st->flags = (uint8_t)((v >> 4 & 7) << 4);
                st->octave = (uint8_t)((v >> 7 & 3) == 3 ? 0 : v >> 7 & 3);
                st->kick = (uint8_t)(v >> 9 & 3);
                st->hat = (uint8_t)(v >> 11 & 3);
            }
            bytes_copy(&psound[p], &r.sound, sizeof r.sound);
            if (psound[p].number >= SOUNDS) psound[p].number = 0;
        }
        make_record(p, &kept[p]);
    }
    if (jt_store_load(SETTINGS_AT, SETTINGS_TAG, &c, sizeof c)) {
        bpm = c.bpm < 60 ? 60 : c.bpm > 200 ? 200 : c.bpm;
        tempo_samples = SR * 15.0f / (float)bpm;
        swing = (float)(c.swing > 16 ? 16 : c.swing) * 0.025f;
        mute = c.mute & 48;
        analog = c.analog & 1;
        pattern = c.pattern & (PATTERNS - 1);
        for (int i = 0; i < 4; i++) P[KICK_TUNE + i] = (float)c.drums[i] * (1.0f / 255.0f);
        channel = c.channel > 16 ? 0 : c.channel;
    }
    make_settings(&kept_settings);
    use_sound(pattern);
}

/* Write every pattern and the settings that differ from what a power-on would bring back.
 * The main loop stops meanwhile (about 0.1 s a pattern); the sound and MIDI clock carry on. */
static bool save_all(void) {
    pattern_rec_t r;
    settings_rec_t c;
    bool ok = true;
    for (int p = 0; p < PATTERNS; p++) {
        make_record(p, &r);
        if (bytes_same(&r, &kept[p], sizeof r)) continue;
        if (jt_store_save((uint16_t)(STORE_AT + 64 * p), pattern_tag(p), &r, sizeof r)) bytes_copy(&kept[p], &r, sizeof r);
        else ok = false;
    }
    make_settings(&c);
    if (!bytes_same(&c, &kept_settings, sizeof c)) {
        if (jt_store_save(SETTINGS_AT, SETTINGS_TAG, &c, sizeof c)) bytes_copy(&kept_settings, &c, sizeof c);
        else ok = false;
    }
    return ok;
}

/* A pattern or its sound differs from what a power-on would bring back. */
static bool unsaved(void) {
    pattern_rec_t r;
    for (int p = 0; p < PATTERNS; p++) {
        make_record(p, &r);
        if (!bytes_same(&r, &kept[p], sizeof r)) return true;
    }
    return false;
}

/* ---- display ---- */
static const char *const LAYER_NAMES[LAYERS] = {"NOTES", "ACCENTS", "SLIDES", "OCTAVES", "KICK", "HAT"};
#define CLEAR_MS 1000
#define RESET_MS 2000

static void block(int x, int y, int w, int h) {
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++) jt_oled_pixel(i, j, true);
}
static void frame(int x, int y, int w, int h) {
    for (int i = x; i < x + w; i++) { jt_oled_pixel(i, y, true); jt_oled_pixel(i, y + h - 1, true); }
    for (int j = y; j < y + h; j++) { jt_oled_pixel(x, j, true); jt_oled_pixel(x + w - 1, j, true); }
}
static char *number(char *p, int v) {
    if (v >= 100) *p++ = (char)('0' + v / 100);
    if (v >= 10) *p++ = (char)('0' + v / 10 % 10);
    *p++ = (char)('0' + v % 10);
    return p;
}
static char *text(char *p, const char *a) { while (*a) *p++ = *a++; return p; }

/* The line: accents and slides on top, the notes as bars (height is pitch), kick and hat
 * below. The layer the keys are editing shows a dot on its empty steps. */
static void draw(int layer, uint16_t touching) {
    for (int s = 0; s < STEPS; s++) {
        const step_t *st = &pat[pattern][s];
        int x = s * 8;
        if (st->flags & ACCENT) block(x + 1, 0, 6, 2);
        else if (layer == ACC) jt_oled_pixel(x + 3, 1, true);
        if (st->flags & SLIDE) block(x + 3, 3, 8, 1);
        else if (layer == SLD) jt_oled_pixel(x + 3, 3, true);
        if (st->flags & GATE) {
            int pitch = st->note + (st->octave & UP ? 12 : 0) - (st->octave & DOWN ? 12 : 0) + 12;   /* 0..36 */
            int h = 2 + pitch * 14 / 36;
            block(x + 1, 22 - h, 6, h);
        } else if (layer == NOTE || layer == OCT) {
            jt_oled_pixel(x + 3, 21, true);
        }
        if (layer == OCT && st->octave) block(x + 3, st->octave & UP ? 5 : 22, 2, 1);
        if (st->kick) block(x + 1, 24, 6, st->kick);
        else if (layer == KICK) jt_oled_pixel(x + 3, 25, true);
        if (st->hat) block(x + 1, 28, st->hat == 3 ? 6 : 3, st->hat == 1 ? 1 : 2);
        else if (layer == HAT) jt_oled_pixel(x + 3, 29, true);
        if (touching >> (15 - s) & 1) frame(x, 5, 8, 18);
    }
    /* the bottom line: the step being played, narrow while acid is quiet under the clock;
     * dots right across while the clock is there and has not started */
    if (ext && !ext_run) {
        for (int x = 1; x < JT_OLED_W; x += 4) jt_oled_pixel(x, 31, true);
    } else if ((ext ? ext_run : playing) && seq.step >= 0) {
        if (ext && ext_mute) block(seq.step * 8 + 3, 31, 2, 1);
        else block(seq.step * 8 + 1, 31, 6, 1);
    }
}

/* While SELECT is held. Under MIDI clock the tempo is the clock's and reads EXT, not BPM. */
static void draw_info(void) {
    char line[17], *p = number(text(line, "PATTERN "), (queued >= 0 ? queued : pattern) + 1);
    int tr = transpose, shown = ext ? (int)(SR * 15.0f / step_samples + 0.5f) : bpm;
    if (tr) {
        p = text(p, tr > 0 ? "  +" : "  -");
        p = number(p, tr > 0 ? tr : -tr);
    }
    *p = 0;
    jt_oled_text(0, 0, line);
    p = number(text(number(line, shown), ext ? " EXT SWING " : " BPM SWING "), (int)(swing * 200.0f + 0.5f));
    *p = 0;
    jt_oled_text(0, 12, line);
    bool dirty = unsaved();
    p = text(text(line, analog ? "ANALOG" : "DIGITAL"), dirty ? "" : " FILTER");
    *p = 0;
    jt_oled_text(0, 24, line);
    if (dirty) jt_oled_text(JT_OLED_W - 8 * 7, 24, "UNSAVED");
}

/* While a button is held: the two settings the knobs now turn and, top right, what the keys
 * now choose: with OSC the sound, with AMP the transposition, with SETTINGS the MIDI channel. */
static void draw_knobs(int layer) {
    for (int i = 0; i < 2; i++) {
        jt_oled_text(0, 16 * i, KNOB_NAMES[layer][i]);
        frame(0, 9 + 16 * i, JT_OLED_W, 6);
        block(2, 11 + 16 * i, (int)(P[KNOBS[layer + 1][i]] * (float)(JT_OLED_W - 4)), 2);
    }
    char label[11], *p = label;
    if (layer == NOTE) p = number(text(p, "SOUND "), psound[pattern].number + 1);
    else if (layer == OCT) {
        int tr = transpose;
        p = number(text(p, tr > 0 ? "TRANSP +" : tr < 0 ? "TRANSP -" : "TRANSP "), tr < 0 ? -tr : tr);
    } else if (layer == HAT) {
        p = channel ? number(text(p, "CH "), channel) : text(p, "CH ALL");
    }
    *p = 0;
    jt_oled_text(JT_OLED_W - 8 * (int)(p - label), 0, label);
}

static void centred(int y, const char *s) {
    int n = 0;
    while (s[n]) n++;
    jt_oled_text((JT_OLED_W - 8 * n) / 2, y, s);
}

/* A held gesture that changes saved or edited work: the question and the time left. */
static void draw_hold(const char *question, int held_ms, int total_ms) {
    centred(2, question);
    centred(13, "KEEP HOLDING");
    frame(0, 24, JT_OLED_W, 8);
    block(2, 26, (JT_OLED_W - 4) * (total_ms - held_ms) / total_ms, 4);
}

/* bit n = button n, bit 6 = SELECT pressed; debounced as in examples/speak */
static uint8_t buttons(void) {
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
        bool on = raw >> i & 1, was = state >> i & 1;
        if (on == was) count[i] = 0;
        else if (++count[i] >= (on ? 2 : 5)) { state ^= (uint8_t)(1u << i); count[i] = 0; }
    }
    return state;
}

/* What just happened, two lines for 0.8 s: a = first line, with n after it unless n < 0. */
static char said[2][17];
static uint32_t said_until;
static void say(uint32_t t, const char *a, int n, const char *b) {
    char *p = text(said[0], a);
    if (n >= 0) p = number(p, n);
    *p = 0;
    *text(said[1], b) = 0;
    said_until = t + 800;
}

int main(void) {
    int layer = NOTE, calm = 0, last_mod = -1, seen_pattern = -1;
    int clock_seen = 0;                     /* MIDI clock as last shown: 0 none, 1 there and not started, 2 running */
    int anchor[2], owns[2] = {0, 0};
    uint16_t last_bits = 0, stable = 0, touched = 0, made = 0, edited = 0;
    uint8_t held = 0, leds = 0xFF, as_shift = 0, fresh_note = 0;
    uint32_t led_until[LAYERS] = {0}, info_until = 0, select_since = 0, clear_since = 0, hold_since = 0;
    int select_mode = 0;                    /* 0 up, 1 held as shift (a tap if nothing follows), 2 used up */
    int clearing = -1;                      /* the layer whose clear is counting down */
    int holding = -1;                       /* with SELECT held: ACC counts down a paste, OCT a save */
    bool shift_acted = false;
    int32_t enc_last;

    jt_init();
    reset_all();
    load_all();
    jt_tape_init(&tape, tape_buf, TAPE);
    jt_filter(1000, 0);
    jt_audio_init(render);
    jt_usb_init();

    for (int i = 0; i < 6; i++) { held = buttons(); jt_delay_ms(8); }

    /* SELECT held at power-on: a factory reset once it has been held for 2 s more. Nothing
     * plays meanwhile; the time is the audio clock's, as everywhere else. SELECT alone: when
     * the LED/key chip does not answer, its buttons all read as held (jt_keys_raw then returns
     * FF), and the first readings after power-on can show the same. */
    if (held == 64) {
        uint32_t from = audio_blocks * 2, ms = 0;
        playing = false;
        while (held == 64 && ms < RESET_MS) {
            jt_oled_clear();
            draw_hold("FACTORY RESET?", (int)ms, RESET_MS);
            jt_oled_flush();
            jt_delay_ms(8);
            held = buttons();
            ms = audio_blocks * 2 - from;
        }
        if (held == 64) {
            jt_oled_clear();
            centred(12, "RESETTING");
            jt_oled_flush();
            jt_irq_off();
            reset_all();
            jt_irq_on();
            say(audio_blocks * 2, "FACTORY RESET", -1, save_all() ? "SAVED" : "NOT SAVED");
            said_until += 700;
        }
        jt_irq_off();
        seq.step = -1;
        seq.left = 0.0f;
        playing = true;
        jt_irq_on();
    }
    enc_last = jt_encoder();
    anchor[0] = jt_pot(JT_ADC_CUTOFF);
    anchor[1] = jt_pot(JT_ADC_RESONANCE);

    for (;;) {
        jt_delay_ms(8);
        uint32_t t = audio_blocks * 2;
        uint8_t now = buttons(), pressed = (uint8_t)(now & ~held), released = (uint8_t)(held & ~now);
        held = now;
        bool escape = (now & 1) && (now & 32);

        /* keyboard: two agreeing readings to change, a few empty ones to let go */
        uint16_t bits = jt_keyboard();
        if (bits && bits == last_bits) { stable = bits; calm = 0; }
        else if (!bits && ++calm >= 3) stable = 0;
        last_bits = bits;
        uint16_t down = (uint16_t)(stable & ~touched), up = (uint16_t)(touched & ~stable);
        touched = stable;

        /* A held button turns the knobs and SELECT into that layer's. Held SELECT is a shift
         * key; a button pressed during it is a switch (filter type, mutes, copy) or the start
         * of a held gesture (paste, save), not a hold. */
        bool shift = select_mode == 1 && (now & 64);
        if (!escape)
            for (int i = 0; i < LAYERS; i++)
                if (pressed >> i & 1) {
                    if (shift) {
                        if (i == SLD) { analog = !analog; if (!analog) jt_filter(1000, 0); info_until = t + 900; }
                        else if (i == KICK || i == HAT) { mute ^= (uint8_t)(1u << i); info_until = t + 900; }
                        else if (i == NOTE) { copy_pattern(); say(t, "PATTERN ", clip_from + 1, "COPIED"); }
                        else if (i == ACC && clip_from < 0) say(t, "NOTHING", -1, "COPIED YET");
                        else { holding = i; hold_since = t; }
                        as_shift |= (uint8_t)(1u << i);
                        shift_acted = true;
                    } else layer = i;
                }
        as_shift &= now;
        int mod = -1;
        for (int i = LAYERS - 1; i >= 0; i--)
            if ((now >> i & 1) && !(as_shift >> i & 1) && !escape) mod = i;

        if (pressed & 64) {
            select_mode = 2;
            if (mod >= 0) { clearing = mod; clear_since = t; }
            else if (!stable) { select_mode = 1; select_since = t; shift_acted = false; }
        }
        if (released & 64) {
            if (select_mode == 1 && !shift_acted && t - select_since < 500) {
                jt_irq_off();
                if (ext && ext_sync) {                      /* the master counts the bar: quiet, or back at its place */
                    ext_mute = !ext_mute;
                    if (ext_mute) quiet();
                } else if (ext) {                           /* a clock that sent no start: start at the next tick, or stop */
                    ext_run = !ext_run;
                    if (ext_run) { seq.step = -1; clk.count = 0; seq.left = BIG; }
                    else silence();
                } else {
                    playing = !playing;
                    if (playing) { seq.step = -1; seq.left = 0.0f; }
                }
                jt_irq_on();
            }
            select_mode = 0;
        }
        shift = select_mode == 1 && (now & 64);
        if (shift && t - select_since > 250) info_until = t + 200;

        if (clearing >= 0) {                                /* SELECT must stay down for a second */
            if (!(now & 64) || mod != clearing) clearing = -1;
            else if (t - clear_since >= CLEAR_MS) {
                clear(clearing);
                say(t, LAYER_NAMES[clearing], -1, "CLEARED");
                clearing = -1;
            }
        }
        if (holding >= 0) {                                 /* SELECT and the button, for a second */
            if (!(now & 64) || !(now >> holding & 1)) holding = -1;
            else if (t - hold_since >= CLEAR_MS) {
                if (holding == ACC) {
                    int to = paste_pattern();
                    last_mod = -2;                          /* the knobs wait until they are moved */
                    say(t, "PATTERN ", to + 1, "PASTED");
                } else {
                    jt_oled_clear();
                    centred(12, "SAVING");
                    jt_oled_flush();
                    bool ok = save_all();
                    say(audio_blocks * 2, ok ? "SAVED" : "SAVE FAILED", -1, "");
                }
                holding = -1;
            }
        }

        /* SELECT turn */
        int steps = (jt_encoder() - enc_last) / 8;
        if (steps) {
            enc_last += steps * 8;
            if (stable && !shift && mod < 0) {              /* held steps: pitch, or drum level */
                for (int s = 0; s < STEPS; s++) {
                    step_t *st = &pat[pattern][s];
                    if (!(stable >> (15 - s) & 1)) continue;
                    if (layer == KICK && st->kick) { int v = st->kick + steps; st->kick = (uint8_t)(v < 1 ? 1 : v > 3 ? 3 : v); }
                    else if (layer == HAT && st->hat) { int v = st->hat + steps; st->hat = (uint8_t)(v < 1 ? 1 : v > 3 ? 3 : v); }
                    else if (layer <= OCT && (st->flags & GATE)) {
                        int v = st->note + steps;
                        st->note = fresh_note = (uint8_t)(v < 0 ? 0 : v > 12 ? 12 : v);
                    }
                }
                edited |= stable;
            } else if (mod >= 0) {
                for (int i = 0; i < steps; i++) evolve(mod);
                for (int i = 0; i > steps; i--) revert();
            } else if (shift) {
                float w = swing + 0.025f * (float)steps;
                swing = w < 0.0f ? 0.0f : w > 0.4f ? 0.4f : w;
                shift_acted = true;
                info_until = t + 900;
            } else {
                if (!ext) {                                 /* under MIDI clock the tempo is the clock's */
                    bpm += steps;
                    bpm = bpm < 60 ? 60 : bpm > 200 ? 200 : bpm;
                    tempo_samples = SR * 15.0f / (float)bpm;
                }
                info_until = t + 900;
            }
        }

        /* keys: with SELECT held, a pattern; with OSC held, a sound; with AMP, the transposition;
         * with SETTINGS, the MIDI channel; otherwise the steps */
        if (shift) {
            int k = jt_keyboard_lowest(down);
            if (k >= 0) { queued = k; shift_acted = true; info_until = t + 900; }
            edited |= stable;
        } else if (mod >= 0) {
            int k = jt_keyboard_lowest(down);
            if (k >= 0 && mod == NOTE) {
                jt_irq_off();
                choose_sound(pattern, k);
                use_sound(pattern);
                jt_irq_on();
                last_mod = -2;
            } else if (k >= 0 && mod == OCT) {
                transpose = k - 1;                          /* the lowest key is B: the C key is "as written" */
            } else if (k >= 0 && mod == HAT) {
                channel = channel == k + 1 ? 0 : (uint8_t)(k + 1);
            }
            edited |= stable;
        } else {
            for (int s = 0; s < STEPS; s++) {
                uint16_t b = JT_KEYBOARD_BIT(s);
                step_t *st = &pat[pattern][s];
                bool there = has(layer, st);
                if (layer == NOTE || layer == KICK || layer == HAT) {       /* add at once, remove on letting go */
                    if ((down & b) && !there) {
                        toggle(layer, s);
                        if (layer == NOTE) st->note = fresh_note;
                        made |= b;
                    }
                    if ((up & b) && !(made & b) && !(edited & b) && there) toggle(layer, s);
                } else if (down & b) {
                    toggle(layer, s);
                }
            }
        }
        made &= stable;
        edited &= stable;

        /* knobs: cutoff and resonance, or the held button's pair; each waits until it is moved.
         * A new pattern brings its own sound, and a CC moves a setting: then too. */
        int playing_pattern = pattern;
        if (playing_pattern != seen_pattern) { seen_pattern = playing_pattern; last_mod = -2; }
        if (mod != last_mod) {
            last_mod = mod;
            anchor[0] = jt_pot(JT_ADC_CUTOFF);
            anchor[1] = jt_pot(JT_ADC_RESONANCE);
            owns[0] = owns[1] = 0;
        }
        jt_irq_off();
        uint32_t moved = cc_moved;
        cc_moved = 0;
        jt_irq_on();
        for (int i = 0; i < 2; i++) {
            int raw = jt_pot(i == 0 ? JT_ADC_CUTOFF : JT_ADC_RESONANCE), d = raw - anchor[i];
            if (moved >> KNOBS[mod + 1][i] & 1) { anchor[i] = raw; owns[i] = 0; d = 0; }
            if (!owns[i] && (d > 90 || d < -90)) owns[i] = 1;
            if (owns[i]) {
                float v = raw >= 4000 ? 1.0f : (float)raw * (1.0f / 4000.0f);
                jt_irq_off();
                if (pattern == seen_pattern) set_param(KNOBS[mod + 1][i], v);   /* not into a pattern just begun */
                jt_irq_on();
            }
        }

        /* The clock arriving with no start, and the clock going, both leave acid stopped: say so. */
        int clock_now = !ext ? 0 : ext_run ? 2 : 1;
        if (clock_now != clock_seen) {
            if (clock_now == 1 && clock_seen == 0) say(t, "MIDI CLOCK", -1, "WAITING");
            else if (clock_now == 0) say(t, "MIDI CLOCK", -1, "GONE");
            clock_seen = clock_now;
        }

        /* lights: the open layer, and flashes for accents, kick and hat */
        uint8_t f = fired, want = (uint8_t)(1u << layer);
        fired = 0;
        static const uint8_t FLASH[3] = {ACC, KICK, HAT};
        static const uint8_t BIT[3] = {2, 16, 32};
        for (int i = 0; i < 3; i++) {
            if (f & BIT[i]) led_until[FLASH[i]] = t + 60;
            if (t < led_until[FLASH[i]]) want ^= (uint8_t)(1u << FLASH[i]);
        }
        if (want != leds) { leds = want; jt_leds(leds); }

        jt_oled_clear();
        if (clearing >= 0) {
            char q[17], *p = text(text(q, "CLEAR "), LAYER_NAMES[clearing]);
            *p++ = '?';
            *p = 0;
            draw_hold(q, (int)(t - clear_since), CLEAR_MS);
        } else if (holding == OCT) {
            draw_hold("SAVE ALL?", (int)(t - hold_since), CLEAR_MS);
        } else if (holding == ACC) {
            char q[17], *p = number(text(number(text(q, "PASTE "), clip_from + 1), " ON "), (queued >= 0 ? queued : pattern) + 1);
            *p++ = '?';
            *p = 0;
            draw_hold(q, (int)(t - hold_since), CLEAR_MS);
        } else if (t < said_until) {
            if (said[1][0]) { centred(6, said[0]); centred(18, said[1]); }
            else centred(12, said[0]);
        } else if (mod >= 0) draw_knobs(mod);
        else if (t < info_until) draw_info();
        else draw(layer, stable);
        jt_oled_flush();
    }
}
