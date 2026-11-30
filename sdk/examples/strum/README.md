# strum: a 16-string physical-modeled strumplate and autoharp

The 16 capacitive touch keys are 16 waveguide strings tuned to the active chord or scale.
Swipe across the keys to strum (swipe speed sets velocity), turn **SELECT** with the other
hand to change chords, and tap **SELECT** to palm-mute.

```sh
make APP=strum flash
```

## Main play controls

| Control | Does |
|---|---|
| 16 touch keys | Pluck or swipe-strum the 16 strings; swipe speed controls pick velocity |
| **SELECT** turn | Step through the 8-chord wheel (or transpose the root in Free Chord mode) |
| **SELECT** tap | Palm-mute: smoothly choke all ringing strings and clear latched drones |
| Hold **SELECT** + touch key | Latch or unlatch a sympathetic drone on that string |
| **CUTOFF**, **RESONANCE** | Hardware analog filter (body warmth and resonant feedback), once moved |

## The six panel buttons

Tap a button for its quick toggle or cycle. Hold a button to edit its settings with the
two knobs, **SELECT**, and the touch keys; knobs wait until moved before taking over.

| Button | Tap | Hold + touch keys | Hold + **CUTOFF** / **RESONANCE** | Hold + **SELECT** turn |
|---|---|---|---|---|
| **OSC** | Next physical model (`HARP`, `STEEL`, `KOTO`, `CLAV`, `EBOW`, `BELL`) | Keys 1–6 pick model directly | Pick brightness / buzz or ring | Cycle model |
| **LFO** | Toggle Chord Wheel vs Free Chord | Piano keys set the root note | Vibrato rate / vibrato depth | Chord quality (`MAJOR`..`MIN9`) |
| **FILTER** | Toggle analog filter envelope tracking | — | Reverb mix / reverb size | Sympathetic drone level |
| **AMP** | Toggle open sustain vs damped release | — | String decay / velocity sensitivity | Octave (`-1`..`+1`) |
| **ARP** | Auto-strum on / off | Keys 1–6 pick pattern (`DOWN`, `UP`, `FOLK`, `ROLL`, `TREM`, `WALTZ`) | Strum spread / swing | Tempo (60–180 BPM) |
| **SETTINGS** | Next tuning (`CHORD`, `PENTA`, `HIRA`, `LYDIAN`, `FIFTH`, `CHROM`) | Keys 1–6 pick tuning directly | — | USB MIDI out on / off |

Hold **SETTINGS** and hold **SELECT** for one second to save the current settings to
EEPROM (`jt_store_save`).

## MIDI

- **USB MIDI out**: strumming and auto-strum send note-on/note-off with swipe velocity.
- **MIDI in** (USB, or the JT-4000M MIDI socket): holding two or more notes re-tunes all
  16 strings across octaves to that chord (`MIDI` appears on the display). A single note
  plucks the waveguide directly. CC 74 controls cutoff, CC 71 resonance, and CC 123 mutes.

## How the sound is made

Eight polyphonic waveguide strings (512-sample float delay lines, supporting down to C2)
use a 2-point FIR damping lowpass, a first-order Thiran allpass for fractional delay
tuning, and a pitch-compensated decay gain so low and high strings decay evenly.
`KOTO` adds a contractive asymmetric bridge nonlinearity inside the loop; `EBOW` feeds
continuous soft friction excitation while a key is held; `BELL` adds a struck-bar
overtone at ratio 2.756. The strings sum into `jt_reverb_t` at 16 kHz, then through the
synth's analog filter.
