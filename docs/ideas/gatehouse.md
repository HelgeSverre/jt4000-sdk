# gatehouse: a gated-reverb firmware for the JT-4000

Status: built as `sdk/examples/gatehouse` (simulator-checked, not yet confirmed on the synth). The controls there differ from the sketch below: SELECT turn alone is tempo, SELECT press toggles the gate, save is SETTINGS + SELECT press, and the shape changes only the hold phase (Release applies to all shapes). See `sdk/examples/gatehouse/README.md`.

Concept notes for a firmware built around the effect mat3darts asked for in the r/synthesizers
launch thread (`1y7wf3h`, December 2026): a gated reverb with six controls.

| Control | Purpose |
|---|---|
| Reverb Mix | Wet/dry balance |
| Reverb Decay | Length of the tail |
| Reverb Damp | Tone of the tail |
| Gate Hold | How long the tail stays open |
| Gate Release | How smoothly it closes |
| Gate Depth | How strongly the tail is reduced |

## The constraint that shapes it

The JT-4000 has no audio input. A gated reverb here processes the synth's own sound, so the
firmware needs a sound source worth gating. The classic gated-reverb sound is a snare or tom
fill, so the source is an 80s drum kit plus a stab synth.

Because the firmware knows when every hit starts, the gate opens on the trigger itself. A
hardware gate fed from a microphone has to detect the hit with a threshold; this one cannot
miss a soft hit or chatter on a loud one. An envelope-follower mode stays available for
sustained synth notes.

## Signal path

```
 drums ─┬─────────────────────────────── dry ──────────────┐
 stabs ─┤                                                  ├─► DAC ─► analog LPF ─► out
        └─► per-voice send ─► ÷2 ─► jt_reverb ─► gate VCA ─► ×2 ─┘   (32 kHz)
                              (16 kHz, 5 KiB)    ▲
                                note-on trigger ─┘ (or follower on the dry signal)
```

- **Per-voice send**, as on an 80s desk: snare and toms send a lot, kick a little, hats none.
  Fixed per drum, with one global Mix on top.
- **Reverb**: the existing `jt_reverb_t` (four cross-fed lines, 28–51 ms at 16 kHz, feedback
  up to 0.985). Decay → `decay`, Damp → `damp`. Gated reverb wants a dense, long tail that the
  gate cuts, so Decay maps to the upper range by default.
- **Gate**: applied to the wet signal only. Gain = `1 − depth × (1 − env)`. Depth 0 leaves a
  plain reverb, 1 cuts the tail to silence.
- The analog filter sits after the DAC, so CUTOFF/RESONANCE shape dry and wet together.

## The gate as an SDK primitive

Other examples (`groove`, `trance`, `soundbox`) could use it, so it belongs in `jt_dsp.h`:

```c
/* ---- gate: opens on a trigger or when the key signal crosses a threshold ---- */
typedef struct {
    float hold, release, depth;   /* seconds, seconds, 0..1 */
    float threshold;              /* 0: trigger-keyed only */
    float env, follow, timer, fall;
} jt_gate_t;
void  jt_gate_set(jt_gate_t *g, float rate);        /* after changing release */
void  jt_gate_trigger(jt_gate_t *g);                /* open now: call on a hit */
float jt_gate_next(jt_gate_t *g, float key, float x, float rate);
```

```c
void jt_gate_set(jt_gate_t *g, float rate) { g->fall = expf(-1.0f / (g->release * rate + 1.0f)); }
void jt_gate_trigger(jt_gate_t *g) { g->timer = g->hold; }

float jt_gate_next(jt_gate_t *g, float key, float x, float rate) {
    float a = fabsf(key);
    g->follow += (a - g->follow) * (a > g->follow ? 0.5f : 0.002f);
    if (g->threshold > 0.0f && g->follow > g->threshold) g->timer = g->hold;
    if (g->timer > 0.0f) {
        g->timer -= 1.0f / rate;
        g->env += (1.0f - g->env) * 0.3f;          /* ~0.2 ms attack at 16 kHz: no click */
    } else {
        g->env *= g->fall;                         /* exponential release */
    }
    return x * (1.0f - g->depth * (1.0f - g->env));
}
```

Cost: 8 floats, a few ops per sample. With the reverb's 5 KiB, the effect needs under 6 KiB of
the 32 KiB RAM.

## Gate shapes

A SELECT-turn on the GATE page picks the shape of `env` during Hold. All three are the same
state machine with a different curve.

| Shape | During Hold | Reference |
|---|---|---|
| `GATE` | flat, then Release | 1980 SSL talkback-compressor + noise-gate sound |
| `NONLIN` | slow sag, then a hard cut | non-linear reverb programs of early-80s digital units |
| `REVERSE` | rises, then a hard cut | reverse-reverb programs of the same units |

## Panel layout

Six controls split into two pages of three: left knob, right knob, SELECT turn.

| Control | Does |
|---|---|
| Touch keys 1–8 | Kick, snare, clap, rim, low/mid/high tom, hat |
| Touch keys 9–16 | Stab synth, one octave of a scale |
| **CUTOFF**, **RESONANCE** | Analog filter |
| Hold **FILTER** + CUTOFF / RESONANCE / SELECT | **REVERB** page: Decay / Damp / Mix |
| Hold **AMP** + CUTOFF / RESONANCE / SELECT | **GATE** page: Hold / Release / Depth |
| Hold **AMP** + touch key 1–3 | Shape: `GATE`, `NONLIN`, `REVERSE` |
| **ARP** | Play / stop a built-in 80s beat (so both hands are free for the knobs) |
| Hold **ARP** + SELECT turn | Tempo; Gate Hold can lock to 1/16, 1/8, 1/4 |
| **OSC** | Gate key: `HIT` (trigger) or `FOLLOW` (threshold on the dry signal) |
| **SETTINGS** + hold SELECT | Save to EEPROM |

Knobs do nothing on a page change until moved, as in `soundbox`.

## Display

128×32 shows the tail as it happens: a dense bar graph of the wet level scrolling left, with
the gate envelope drawn over it as a line (attack, Hold plateau, Release slope, floor at
`1 − depth`). While a page is held, the three values show as labelled bars along the bottom row.

## Name

Existing examples use one lowercase word (`zapbox`, `rungler`, `spore`, `override`).

| Name | Reasoning |
|---|---|
| **`gatehouse`** (pick) | Gate + house (the room the reverb models). Reads as a word, says what it does. |
| `talkback` | The origin story: a studio talkback mic compressor with a gate on it. Good story, less obvious to a newcomer. |
| `stoneroom` | The live room where the sound was discovered. Evocative, but names a real studio's room. |
| `chokehold` | The gate choking the tail. Fun, slightly aggressive. |

## Build order

1. `jt_gate_t` in `sdk/src/dsp.c` + a host-build test that checks Hold length and Release
   time constant against the sample count.
2. Drum voices (reuse `groove`'s kick/snare/hat; add three pitched toms and a clap).
3. Send/reverb/gate chain at 16 kHz, then the two pages and the display.
4. Built-in beat, tempo-locked Hold, shapes, EEPROM.
5. Hardware check on both JT-4000 and JT-4000M.
