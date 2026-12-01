# bioswarm: alien forest and insect physical modeler

Three cult bio-acoustic physical and noise engines feed a Bode Hilbert frequency shifter,
a 16 kHz forest canopy reverb, and the synth's real analog lowpass filter:

- **FAUNA**: 5-segment Kelly-Lochbaum vocal tract + nonlinear mass-spring glottis (6 species:
  `BIRD`, `FROG`, `WORM`, `HOWL`, `ALIEN`, `CLICK`).
- **SYNSECT**: dual impulse-clocked wing-stridulation swarm driving 4 high-Q chitin SVFs.
- **CHIMERA**: zero-oscillator white noise into 3 pitch-tracked ultra-resonant bandpasses.
- **SWARM**: hybrid forest layering `CHIMERA` wind + `SYNSECT` insects + `FAUNA` calls.

```sh
make APP=bioswarm flash
```

## Main play controls

| Control | Does |
|---|---|
| 16 touch keys | Play the active bio-acoustic engine across the selected scale |
| **SELECT** turn | Continuously morph creature throat / insect body / wind intervals |
| **SELECT** tap | Trigger a randomized alien creature call |
| **CUTOFF**, **RESONANCE** | Hardware analog lowpass filter (full self-oscillation range), once moved |

## The six panel buttons

| Button | Tap | Hold + touch keys | Hold + **CUTOFF** / **RESONANCE** | Hold + **SELECT** turn |
|---|---|---|---|---|
| **OSC** | Cycle engine (`FAUNA`, `SYNSECT`, `CHIMERA`, `SWARM`) | Keys 1–6 pick species/variant | Throat size / glottal grit & breath | Cycle engine |
| **LFO** | Toggle S&H articulation | — | Articulation rate / depth | Pitch glide (0–100%) |
| **FILTER** | Toggle Bode alien frequency shifter | — | Bode shift (`-120`..`+120 Hz`) / reverb mix | Reverb size |
| **AMP** | Toggle sustain/drone vs call envelope | — | Attack swell / release | Octave (`-1`..`+1`) |
| **ARP** | Toggle autonomous Alien Forest Ecosystem | — | Ecosystem density / chaos | Tempo (50–180 BPM) |
| **SETTINGS** | Cycle scale (`HIJAZ`, `HIRA`, `WHOLE`, `CHROM`) | Keys 1–4 pick scale | — | — |

Hold **SETTINGS** and hold **SELECT** for one second to save settings to EEPROM (`0x0A00`).
USB MIDI and the JT-4000M MIDI socket trigger creature calls; CC 74 controls cutoff, CC 71
resonance, CC 1 articulation depth, and CC 123 releases notes.

## Display

In `FAUNA` and `SWARM`, draws an alien glottal eye beside a flexing 5-segment creature
vocal tract reacting to the real reflection coefficients `k[0..4]`. In `SYNSECT`, draws
darting alien insect swarms; in `CHIMERA`, swirling triple-peak spectral wind ribbons.
