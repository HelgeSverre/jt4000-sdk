# override: Buffer Override, I Wish micro-loop freezer and Geometer glitch deck

Six internal psy/goa source grooves feed a 4096-sample (32 kHz) live ring buffer. Hold
touch keys to fire 16 live FSU glitch pads (Buffer Override, Tape-Stop, Reverse, Geometer,
Hilbert Spiral, Laser Disperse), or switch to **IWISH** mode to freeze and play pitch-tracked
micro-loops straight out of the live groove.

```sh
make APP=override flash
```

## Main play controls

| Control | Does |
|---|---|
| 16 touch keys (**GLITCH**) | 1–4 Buffer Override (`/2`..`/16`), 5–6 Micro-Stutter, 7–8 Tape-Stop, 9–10 Reverse, 11–12 Geometer, 13–14 Hilbert Spiral (`+75`/`-75 Hz`), 15–16 Laser Disperse |
| 16 touch keys (**IWISH**) | Freeze and loop `round(32000 / note_hz)` samples at that key's pitch (`B2`..`D4`) |
| **SELECT** turn | Live Buffer Divisor / freeze scrub offset |
| **SELECT** tap | Play / pause internal source (frozen buffer stays live when paused) |
| **CUTOFF**, **RESONANCE** | Hardware analog lowpass filter, once moved |

## The six panel buttons

| Button | Tap | Hold + touch keys | Hold + **CUTOFF** / **RESONANCE** | Hold + **SELECT** turn |
|---|---|---|---|---|
| **OSC** | Next source (`ACID`, `FMGRID`, `BREAK`, `ALIEN`, `DRONE`, `NOISE`) | Keys 1–6 pick source | Source tone / drive | Cycle source |
| **LFO** | Toggle Buffer Override divisor LFO | — | Forced buffer size / divisor | Smooth crossfade |
| **FILTER** | Toggle Hilbert spiral feedback | — | Shift freq (`-150`..`+150 Hz`) / feedback | Geometer grit |
| **AMP** | Toggle overdrive grit (`I WISH` bite) | — | Wet/dry glitch mix / overdrive | Octave (`-1`..`+1`) |
| **ARP** | Toggle 16-step auto-glitch sequencer | Keys 1–16 cycle each step's FX slot | Glitch density / swing | Tempo (90–175 BPM) |
| **SETTINGS** | Toggle `GLITCH` pads vs `IWISH` pitch freezer | — | — | — |

Hold **SETTINGS** and hold **SELECT** for one second to save settings to EEPROM (`0x0800`).
Incoming USB MIDI or JT-4000M DIN MIDI Note-On triggers **IWISH** pitch-quantized
micro-looping at that exact note; CC 74 controls cutoff and CC 71 resonance.

## Display

Draws a live DestroyFX Geometer-style polygonized waveform connecting extracted peaks and
landmarks of the live/frozen audio buffer above a 16-step glitch timeline bar.
