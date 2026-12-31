/* MONO: a three-oscillator bass and drone synth. Touch keys B2..D4,
 * USB MIDI and the JT-4000M MIDI socket all play one voice.
 *
 * OSC       oscillator 1..3, wave, level, octave, coarse, fine, pulse width
 * LFO       wave, rate, pitch, cutoff and pulse width depths
 * FILTER    cutoff, resonance, envelope amount, ADSR, key tracking, digital/analog
 * AMP       ADSR, drive, noise, velocity to amp and filter
 * ARP       PLAY: drone latch, glide, glide mode, note priority, trigger
 * SETTINGS  patch, MIDI channel, transpose, master volume
 * CUTOFF and RESONANCE always control the filter. Turn SELECT to browse,
 * tap to edit, turn to change, tap again to browse.
 * Hold SELECT + key to recall, + ARP to latch, + OSC to panic,
 * + SETTINGS for 1 s to save the current patch and global settings.
 */
#include "mono.h"
#include "jt_menu.h"
#include "patches.h"

static int16_t v[PARAMS] = {[OSC] = 1, [VOLUME] = 82};
static const char *const waves[] = {"SAW", "SQUARE", "TRI", "SINE"};
static const char *const shapes[] = {"SINE", "TRI", "SQUARE", "RANDOM"};
static const char *const modes[] = {"DIGITAL", "ANALOG"};
static const char *const off_on[] = {"OFF", "ON"};
static const char *const glide_modes[] = {"LEGATO", "ALWAYS"};
static const char *const priorities[] = {"LAST", "LOW", "HIGH"};
static const char *const triggers[] = {"SINGLE", "MULTI"};

/* Same menu items as jt_menu. SELECT must act on release here so it can
 * double as a modifier. The bounds also validate the on-disk values. */
#define ITEM(id, name, lo, hi, labels) [id] = {name, &v[id], lo, hi, labels}
#define PERCENT(id, name) ITEM(id, name, 0, 100, 0)
#define OSC_ITEMS(i) \
    ITEM(i + WAVE, "Wave", 0, 3, waves), PERCENT(i + LEVEL, "Level"), \
    ITEM(i + OCTAVE, "Octave", -2, 2, 0), ITEM(i + COARSE, "Coarse", -12, 12, 0), \
    ITEM(i + FINE, "Fine", -50, 50, 0), ITEM(i + WIDTH, "Width", 10, 90, 0)
#define ADSR(a) PERCENT(a, "Attack"), PERCENT(a + 1, "Decay"), PERCENT(a + 2, "Sustain"), PERCENT(a + 3, "Release")
static const jt_menu_item_t items[PARAMS] = {
    OSC_ITEMS(0), OSC_ITEMS(OSC_SIZE), OSC_ITEMS(2 * OSC_SIZE),
    ITEM(LFO_WAVE, "Wave", 0, 3, shapes), PERCENT(RATE, "Rate"),
    PERCENT(PITCH, "Pitch"), PERCENT(SWEEP, "Cutoff"), PERCENT(PWM, "PWM"),
    ITEM(CUT, "Cutoff", 0, 127, 0), ITEM(RES, "Reso", 0, 127, 0),
    ITEM(AMOUNT, "Env amt", -100, 100, 0), ADSR(F_A), PERCENT(TRACK, "Tracking"),
    ITEM(MODE, "Filter", 0, 1, modes),
    ADSR(A_A), PERCENT(DRIVE, "Drive"), PERCENT(NOISE, "Noise"),
    PERCENT(VEL_AMP, "Vel amp"), PERCENT(VEL_CUT, "Vel cut"),
    PERCENT(GLIDE, "Glide"), ITEM(ALWAYS, "Glide on", 0, 1, glide_modes),
    ITEM(PRIORITY, "Priority", 0, 2, priorities), ITEM(MULTI, "Trigger", 0, 1, triggers),
    ITEM(CHANNEL, "MIDI ch", 0, 16, 0), ITEM(TRANSPOSE, "Transp", -24, 24, 0),
    PERCENT(VOLUME, "Volume"), ITEM(SLOT, "Patch", 0, SLOTS - 1, 0),
    ITEM(OSC, "Osc", 1, 3, 0), ITEM(LATCH, "Latch", 0, 1, off_on),
};
static const struct { const char *name; int count; uint8_t id[9]; } pages[] = {
    {"OSC", 7, {OSC, WAVE, LEVEL, OCTAVE, COARSE, FINE, WIDTH}},
    {"LFO", 5, {LFO_WAVE, RATE, PITCH, SWEEP, PWM}},
    {"FILTER", 9, {CUT, RES, AMOUNT, F_A, F_D, F_S, F_R, TRACK, MODE}},
    {"AMP", 8, {A_A, A_D, A_S, A_R, DRIVE, NOISE, VEL_AMP, VEL_CUT}},
    {"PLAY", 5, {LATCH, GLIDE, ALWAYS, PRIORITY, MULTI}},
    {"SETTINGS", 4, {SLOT, CHANNEL, TRANSPOSE, VOLUME}},
};
static int page, cursor[6];
static bool editing;

static int bound(int x, int lo, int hi) { return x < lo ? lo : x > hi ? hi : x; }
static int selected(void) {
    int id = pages[page].id[cursor[page]];
    return id < OSC_SIZE ? id + (v[OSC] - 1) * OSC_SIZE : id;
}

/* Held in press order. USB, DIN and the keyboard can all hold the same
 * pitch. Count repeated note-ons from a single channel separately. */
#define LOCAL 32
typedef struct { uint8_t source, key, velocity, count; } note_t;
static note_t stack[256];
static int held, key = 48, velocity = 100;
static bool gate, pedal[LOCAL + 1];
static int bend, wheel;

static void update_note(bool strike) {
    if (held) {
        int best = held - 1;
        for (int i = 0; i < held - 1; i++)
            if ((v[PRIORITY] == LOW && stack[i].key < stack[best].key) ||
                (v[PRIORITY] == HIGH && stack[i].key > stack[best].key)) best = i;
        key = stack[best].key;
        velocity = stack[best].velocity;
    }
    bool on = held || v[LATCH];
    if (on) voice_note(key, velocity, !gate || (strike && v[MULTI]), gate);
    else if (gate) voice_off(false);
    gate = on;
}

static void remove_note(int i) {
    for (; i + 1 < held; i++) stack[i] = stack[i + 1];
    held--;
}

static void note(int source, int number, int vel) {
    int i = 0;
    while (i < held && (stack[i].key != number || stack[i].source != source)) i++;
    if (vel) {
        int count = 1;
        if (i < held) {
            count += stack[i].count;
            remove_note(i);
        }
        if (held == (int)(sizeof stack / sizeof stack[0])) remove_note(0);
        stack[held++] = (note_t){source, number, vel, count > 255 ? 255 : count};
    } else {
        if (i == held || !stack[i].count || --stack[i].count || pedal[source]) return;
        remove_note(i);
    }
    update_note(vel != 0);
}

/* Dropping a channel must also release its notes. Their future note-offs
 * will be filtered out. The player's fingers remain on the keyboard. */
static void release_midi(int source) {
    int keep = 0;
    for (int i = 0; i < held; i++) {
        note_t n = stack[i];
        if (source < 0 ? n.source == LOCAL : n.source != source || n.count) stack[keep++] = n;
    }
    held = keep;
    update_note(false);
}

static void reset_midi(void) {
    for (int i = 0; i < LOCAL; i++) pedal[i] = false;
    bend = wheel = 0;
    voice_expression(0, 0);
}

static const char *notice;
static uint32_t said;
static void say(const char *message) { notice = message; said = samples; }

static void panic(void) {
    held = 0;
    gate = false;
    v[LATCH] = 0;
    reset_midi();
    voice_off(true);
    say("PANIC");
}

/* Each slot has a working copy in RAM, so browsing patches doesn't erase
 * edits. Only the active slot is written on a save. Store offsets are
 * relative to the SDK's 24 KiB area. acid ends below 0x2500. */
#define BASE 0x3000
#define LOCATION(i) (BASE + (i) * 64)
#define PATCH_TAG(i) JT_TAG('M', 'N', '1', 'A' + (i))
#define CONFIG_TAG JT_TAG('M', 'N', 'S', '1')
typedef struct { int8_t slot, channel, transpose, volume; } config_t;
static patch_t patches[SLOTS];
_Static_assert(SLOTS == 16 && sizeof(patch_t) + 8 <= 64, "one EEPROM page per key");
_Static_assert(LOCATION(SLOTS) + sizeof(config_t) + 8 <= JT_STORE_SIZE, "store bounds");

static bool valid(int i, int value) { return value >= items[i].min && value <= items[i].max; }
static void load(void) {
    for (int s = 0; s < SLOTS; s++) {
        patch_t *p = &patches[s];
        bool ok = jt_store_load(LOCATION(s), PATCH_TAG(s), p, sizeof *p);
        for (int i = 0; ok && i < PATCH_SIZE; i++) ok = valid(i, p->v[i]);
        if (!ok) for (int i = 0; i < PATCH_SIZE; i++) p->v[i] = factory[s].patch.v[i];
    }
    config_t c;
    if (jt_store_load(LOCATION(SLOTS), CONFIG_TAG, &c, sizeof c) &&
        valid(SLOT, c.slot) && valid(CHANNEL, c.channel) && valid(TRANSPOSE, c.transpose) && valid(VOLUME, c.volume)) {
        v[SLOT] = c.slot;
        v[CHANNEL] = c.channel;
        v[TRANSPOSE] = c.transpose;
        v[VOLUME] = c.volume;
    }
}

static struct { int anchor; bool owns; } knob[2];
static void pickup(int i) {
    knob[i].anchor = jt_pot(i);
    knob[i].owns = false;
}
static void recall(int slot) {
    v[SLOT] = (int16_t)slot;
    for (int i = 0; i < PATCH_SIZE; i++) v[i] = patches[slot].v[i];
    pickup(0);
    pickup(1);
}

static void change(int id, int value) {
    int next = bound(value, items[id].min, items[id].max);
    if (next == v[id]) return;
    if (id == SLOT) recall(next);
    else {
        v[id] = (int16_t)next;
        if (id < PATCH_SIZE) patches[v[SLOT]].v[id] = (int8_t)next;
    }
    if (id == CHANNEL) {
        reset_midi();
        release_midi(-1);
    }
    voice_apply(v);
    if (id == LATCH || id == PRIORITY || id == SLOT) update_note(false);
}

/* CC numbers shared with the stock firmware follow docs/FIRMWARE-MAP.md.
 * CC1 is a live vibrato offset and never edits a patch. */
static const uint8_t cc[PATCH_SIZE] = {
    24, 16, 20, 115, 111, 113,   25, 17, 21, 116, 112, 114,   26, 18, 22, 117, 118, 119,
    54, 72, 70, 28, 29,          74, 71, 47, 85, 86, 87, 88, 48, 49,
    81, 82, 83, 84, 30, 31, 89, 90,   5, 65, 102, 103,
};

static void controller(int source, int num, int val) {
    switch (num) {
    case 120: case 123: panic(); return;
    case 64:
        pedal[source] = val >= 64;
        if (!pedal[source]) release_midi(source);
        return;
    case 1:
        wheel = val;
        voice_expression(bend, wheel);
        return;
    case 7: change(VOLUME, (val * 100 + 63) / 127); return;
    }
    for (int id = 0; id < PATCH_SIZE; id++) if (num == cc[id]) {
        const jt_menu_item_t *it = &items[id];
        int span = it->max - it->min;
        int step = span < 8 ? val * (span + 1) / 128 : (val * span + 63) / 127;
        if (it->min < 0 && val == 64) step = -it->min;
        if (id == CUT || id == RES) pickup(id - CUT);
        change(id, it->min + step);
        return;
    }
}

static void midi(void) {
    uint8_t ev[4];
    while (jt_midi_get(ev)) {
        int channel = ev[1] & 15;
        if (v[CHANNEL] && channel + 1 != v[CHANNEL]) continue;
        int source = channel + ((ev[0] & JT_MIDI_SOCKET) ? 16 : 0);
        int a = ev[2] & 127, b = ev[3] & 127;
        switch (ev[0] & 15) {
        case 8: note(source, a, 0); break;
        case 9: note(source, a, b); break;
        case 11: controller(source, a, b); break;
        case 14:
            bend = (b << 7 | a) - 8192;
            voice_expression(bend, wheel);
            break;
        }
    }
}

static void save(void) {
    midi();
    int s = v[SLOT];
    config_t c = {s, v[CHANNEL], v[TRANSPOSE], v[VOLUME]};
    bool ok = jt_store_save(LOCATION(s), PATCH_TAG(s), &patches[s], sizeof(patch_t));
    midi();
    if (ok) ok = jt_store_save(LOCATION(SLOTS), CONFIG_TAG, &c, sizeof c);
    say(ok ? "SAVED" : "SAVE FAILED");
}

/* Display. The small filter curve follows the envelope, key tracking and
 * modulation. The text on the edit line shows the base value. */
static char *number(char *out, int value) {
    char tmp[6];
    int n = 0;
    if (value < 0) { *out++ = '-'; value = -value; }
    do { tmp[n++] = (char)('0' + value % 10); value /= 10; } while (value);
    while (n) *out++ = tmp[--n];
    *out = 0;
    return out;
}

static void right(int y, const char *value) {
    int n = 0;
    while (value[n]) n++;
    jt_oled_text(128 - n * 8, y, value);
}

static void value_text(int id) {
    const jt_menu_item_t *it = &items[id];
    int val = v[id];
    if (it->labels) { right(24, it->labels[val - it->min]); return; }
    if (id == CHANNEL && !val) { right(24, "OMNI"); return; }
    char buf[12], *s = buf;
    const char *unit = "%";
    int kind = id < LFO_WAVE ? id % OSC_SIZE : id;
    switch (kind) {
    case SLOT: val++; unit = "/16"; break;
    case CHANNEL: case OSC: case OCTAVE: case RES: unit = ""; break;
    case COARSE: case TRANSPOSE: unit = "st"; break;
    case FINE: case PITCH: unit = "ct"; break;
    case RATE:
        val = (int)(rate_hz(val) * 100.0f + 0.5f);
        s = number(s, val / 100);
        *s++ = '.';
        *s++ = (char)('0' + val / 10 % 10);
        val %= 10;
        unit = "Hz";
        break;
    case CUT: val = (int)(cutoff_hz(val / 127.0f) + 0.5f); unit = "Hz"; break;
    case GLIDE: val = glide_ms(val); unit = "ms"; break;
    case F_A: case A_A: case F_D: case A_D: case F_R: case A_R:
        val = (int)(time_ms(val, id == F_A || id == A_A) + 0.5f);
        unit = "ms";
        break;
    }
    s = number(s, val);
    while (*unit) *s++ = *unit++;
    *s = 0;
    right(24, buf);
}

static void performance(void) {
    static const char *const notes[] = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
    int n = key + v[TRANSPOSE];
    char buf[8];
    if (gate) {
        const char *name = notes[(n + 24) % 12];
        jt_oled_text(0, 8, name);
        number(buf, (n + 24) / 12 - 3);
        jt_oled_text(name[1] ? 16 : 8, 8, buf);
    } else jt_oled_text(0, 8, "--");
    jt_oled_text(40, 8, v[LATCH] ? "LATCH" : gate ? "GATE" : "IDLE");

    jt_oled_text(0, 16, pages[page].name);
    if (!page) {
        number(buf, v[OSC]);
        jt_oled_text(32, 16, buf);
    }
    if (page != 5) {
        char *s = number(buf, cursor[page] + 1);
        *s++ = '/';
        number(s, pages[page].count);
        jt_oled_text(56, 16, buf);
    }
    int edge = 88 + opening * 33 / 1000;
    int peak = v[RES] * 6 / 127;
    jt_oled_line(83, 15, edge - 5, 15, true);
    jt_oled_line(edge - 5, 15, edge, 15 - peak, true);
    jt_oled_line(edge, 15 - peak, edge + 5, 22, true);
    for (int x = 83; x < edge + 4; x += 3)
        for (int y = 18; y <= 22; y += 3)
            if (x <= edge || x - edge <= (y - 16) / 2) jt_oled_pixel(x, y, true);
    int id = selected();
    jt_oled_text(0, 24, editing ? "*" : ">");
    jt_oled_text(8, 24, items[id].name);
    value_text(id);
}

#define SELECT 64
#define MS(t) ((t) * (JT_SAMPLE_RATE / 1000u))
static uint8_t held_buttons;
static uint32_t select_at, save_at;
static bool shifted, saving;

static void draw(uint32_t now) {
    jt_oled_clear();
    bool help = (held_buttons & SELECT) && now - select_at >= MS(300);
    char slot[4];
    number(slot, v[SLOT] + 1);
    jt_oled_text(0, 0, help ? "KEY" : "MONO");
    if (help) jt_oled_text(28, 0, slot);
    right(0, factory[v[SLOT]].name);
    if (saving) {
        jt_oled_text(0, 8, "HOLD TO SAVE");
        int left = 127 - (int)((now - save_at) * 127 / MS(1000));
        for (int y = 23; y < 29; y++) jt_oled_line(0, y, left, y, true);
    } else if (notice && now - said < MS(700)) {
        jt_oled_text(0, 16, notice);
    } else if (help) {
        jt_oled_text(0, 8, "OSC        PANIC");
        jt_oled_text(0, 16, "ARP LATCH");
        right(16, v[LATCH] ? "ON" : "OFF");
        jt_oled_text(0, 24, "SETTINGS    SAVE");
    } else performance();
    jt_oled_flush();
}

/* Button bits follow the lights, plus SELECT. As in simon, two readings
 * eight milliseconds apart must agree on each bit independently. */
static uint8_t buttons(void) {
    static uint8_t now, last;
    uint8_t k = jt_keys_raw(0), raw = 0;
    if (jt_button_osc()) raw |= JT_LED_OSC;
    if (k & JT_KEY_LFO) raw |= JT_LED_LFO;
    if (k & JT_KEY_FILTER) raw |= JT_LED_FILTER;
    if (k & JT_KEY_AMP) raw |= JT_LED_AMP;
    if (k & JT_KEY_ARP) raw |= JT_LED_ARP;
    if (jt_button_settings()) raw |= JT_LED_SETTINGS;
    if (k & JT_KEY_SELECT) raw |= SELECT;
    now = (uint8_t)((now & (raw | last)) | (raw & last));
    last = raw;
    return now;
}

static void knobs(void) {
    for (int i = 0; i < 2; i++) {
        int raw = jt_pot(i), delta = raw - knob[i].anchor;
        if (delta > 90 || delta < -90) knob[i].owns = true;
        if (knob[i].owns) change(CUT + i, (raw * 127 + 2000) / 4000);
    }
}

static int32_t encoder;
static void turn(void) {
    int clicks = (jt_encoder() - encoder) / 8;
    if (!clicks) return;
    encoder += clicks * 8;
    if (held_buttons & SELECT) { shifted = true; return; }
    notice = 0;
    if (!editing) cursor[page] = bound(cursor[page] + clicks, 0, pages[page].count - 1);
    else {
        int id = selected();
        if (id == CUT || id == RES) pickup(id - CUT);
        if (items[id].max - items[id].min >= 90 && (clicks > 1 || clicks < -1)) clicks *= 4;
        change(id, v[id] + clicks);
    }
}

static void panel(uint32_t now) {
    static uint16_t last, stable;
    static int empty;
    uint8_t b = buttons(), down = b & ~held_buttons, up = held_buttons & ~b;
    held_buttons = b;
    uint16_t bits = jt_keyboard(), before = stable;
    if (bits) {
        empty = 0;
        if (bits == last) stable = bits;
    } else if (++empty >= 3) stable = 0;
    last = bits;
    uint16_t fresh = stable & ~before;

    if (down & SELECT) {
        select_at = now;
        shifted = false;
        notice = 0;
    }
    if (b & SELECT) {
        uint8_t combo = (down & SELECT) ? b & 63 : down & 63;
        if (combo || fresh) shifted = true;
        if (combo & JT_LED_OSC) panic();
        else if (combo & JT_LED_ARP) change(LATCH, !v[LATCH]);
        else if (combo == JT_LED_SETTINGS) { saving = true; save_at = now; }
        else if (fresh && !saving) {
            change(SLOT, jt_keyboard_lowest(fresh));
            editing = false;
        }
    } else {
        if ((up & SELECT) && !shifted && now - select_at < MS(400)) editing = !editing;
        for (int i = 0; i < 6; i++) if (down & (1 << i)) {
            page = i;
            editing = false;
            notice = 0;
            jt_leds((uint8_t)(1 << i));
        }
        /* Add before removing so a slide between adjacent keys stays legato. */
        for (int i = 0; i < 16; i++)
            if (fresh & JT_KEYBOARD_BIT(i)) note(LOCAL, 47 + i, 100);
    }
    /* Let go even under SELECT. A patch key never produces a note-on
     * when SELECT is released first, because it is no longer fresh. */
    for (int i = 0; i < 16; i++)
        if (before & ~stable & JT_KEYBOARD_BIT(i)) note(LOCAL, 47 + i, 0);
    if (saving) {
        if (b != (SELECT | JT_LED_SETTINGS) || fresh) saving = false;
        else if (now - save_at >= MS(1000)) { saving = false; save(); }
    }
    turn();
    knobs();
}

int main(void) {
    jt_init();
    load();
    recall(v[SLOT]);
    voice_init(v);
    jt_audio_init(render);
    jt_usb_init();
    draw(0);

    for (int i = 0; i < 6; i++) {
        held_buttons = buttons();
        jt_keyboard();
        for (int j = 0; j < 4; j++) { midi(); jt_delay_ms(2); }
    }
    shifted = true;
    encoder = jt_encoder();
    jt_leds(JT_LED_OSC);
    uint32_t polled = 0, drawn = 0;
    int waits = 0;
    for (;;) {
        midi();
        voice_filter();
        uint32_t now = samples;
        /* In emu.py several SysTick waits can elapse before the next
         * audio interrupt. Poll after four waits even then. */
        if (now - polled >= MS(8) || waits == 4) {
            polled = now;
            waits = 0;
            panel(now);
        }
        if (now - drawn >= MS(32)) { drawn = now; draw(now); }
        else { jt_delay_ms(2); waits++; }
    }
}
