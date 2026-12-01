# zapbox: 2000s psy/goa FX and alien chatter machine

Six 2000s psytrance and darkpsy FX engines feeding a 16 kHz Bode Hilbert frequency-shifter
spiral delay and the synth's analog lowpass filter. The display draws a saucer firing a live
oscilloscope laser beam into a spinning spiral vortex.

```sh
make APP=zapbox flash
```

## Main play controls

| Control | Does |
|---|---|
| 16 touch keys | **SHOTS** mode: 16 curated psy-FX triggers. **GOA** mode: Hijaz (Phrygian Dominant) pitched playable FX |
| **SELECT** turn | Bode Hilbert spiral frequency shift (-180 Hz to +180 Hz) |
| **SELECT** tap | Zap-kill: choke active voices and clear the spiral tail |
| Hold **SELECT** + touch key | Latch or unlatch a continuous alien drone on that key |
| **CUTOFF**, **RESONANCE** | Hardware analog lowpass filter (full self-oscillation range), once moved |

## The six panel buttons

| Button | Tap | Hold + touch keys | Hold + **CUTOFF** / **RESONANCE** | Hold + **SELECT** turn |
|---|---|---|---|---|
| **OSC** | Next engine (`DARKFM`, `LASER`, `FROG`, `BOUNCE`, `ATARI`, `YOW`) | Keys 1–6 pick engine | Warp / Grit | Cycle engine |
| **LFO** | Next mod wave (`S&H`, `SINE`, `DOWN`, `CHAOS`) | Keys 1–4 pick wave | Rate / Depth | Target (`PITCH`, `FILT`, `BOTH`, `WARP`) |
| **FILTER** | Toggle Bode Hilbert spiral delay | Keys 1–8 pick delay time | Spiral mix / feedback | Spiral shift |
| **AMP** | Flip sweep polarity (down zap vs up riser) | — | Decay / Sweep depth | Octave (`-1`..`+1`) |
| **ARP** | Meta-S&H alien chatter generator on / off | Keys 1–4 style (`DARK`, `FRST`, `LASR`, `GOA`) | Density / Chaos | Tempo (BPM) |
| **SETTINGS** | Toggle `SHOTS` vs `GOA` keyboard mode | — | Delay time / Env-to-analog-filter | USB MIDI out on / off |

Hold **SETTINGS** and hold **SELECT** for one second to save settings to EEPROM (`0x0400`).

## How the sound is made

- **DARKFM**: sub-octave modulator FM (modulator 2 octaves below carrier or sweeping into
  sub-audio for darkpsy bubbles) through a resonant bandpass and hard overdrive.
- **LASER**: 24-stage cascaded first-order allpass phase disperser excited by impulses or
  sub-audio pulse trains.
- **FROG**: sub-audio pulse/saw (5–35 Hz) pinging a near-self-oscillating bandpass/lowpass.
- **BOUNCE**: exponential envelope sweeping an LFO from 3 Hz into 85 Hz audio-rate AM/FM.
- **ATARI**: variable-clock 4–9 bit LFSR pitched noise with sample-rate aliasing X-sweep.
- **YOW**: hard-sync/saw through a digital resonant SVF and sine wavefolder into the real
  analog filter.
- **Spiral delay**: 4-stage I/Q allpass Hilbert network + quadrature shift inside an 8 KiB
  16 kHz delay feedback loop.
