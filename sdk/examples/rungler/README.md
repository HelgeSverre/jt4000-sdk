# rungler: pocket Benjolin chaos acid organism

Two wide-range triangle/pulse VCOs (2× oversampled at 64 kHz) drive a comparator PWM stage
and an 8-bit XOR/LFSR Rungler shift register whose top 3 bits form an 8-level R-2R DAC
("Rungle CV") cross-modulating VCO1, VCO2, and an internal SVF—routed through a wavefolder,
24-stage allpass laser disperser, 16 kHz delay/reverb, and the synth's real analog filter.

```sh
make APP=rungler flash
```

## Main play controls

| Control | Does |
|---|---|
| 16 touch keys (**BITFLIP**) | Keys 1–8 flip bits 0–7 of the live 8-bit shift register; keys 9–16 load 8 chaos attractor presets |
| 16 touch keys (**PITCH**) | Play VCO1 chromatically (`B2`..`D4`) while VCO2 and Rungler orbit around it |
| **SELECT** turn | Macro Chaos / Mutation wheel (sweeps cross-mod intensity) |
| **SELECT** tap | Freeze / unfreeze the 8-bit shift-register clock |
| **CUTOFF**, **RESONANCE** | Hardware analog lowpass filter (full self-oscillation range), once moved |

## The six panel buttons

| Button | Tap | Hold + touch keys | Hold + **CUTOFF** / **RESONANCE** | Hold + **SELECT** turn |
|---|---|---|---|---|
| **OSC** | Cycle mix (`PWM`, `TRI+PWM`, `RUNGLE`, `RING`, `DISPERSE`) | Keys 1–5 pick mix | VCO1 freq / VCO2 freq | Cross-FM depth |
| **LFO** | Cycle Rungler loop (`LOOP`, `CHAOS`, `LOCK`) | Keys 1–3 pick loop | Rungle→VCO1 / Rungle→VCO2 | Rungle→Filter |
| **FILTER** | Toggle 24-stage allpass laser disperser | — | Disperser freq / FX mix | Internal SVF resonance |
| **AMP** | Toggle continuous `DRONE` vs `GATE` envelope | — | Decay / Drive & wavefold | Rungle CV slew |
| **ARP** | Toggle tempo-locked VCO2 clock (`SYNC`) vs `FREE` | — | — | Tempo (70–180 BPM) |
| **SETTINGS** | Toggle `BITFLIP` vs `PITCH` touch keys | — | — | — |

Hold **SETTINGS** and hold **SELECT** for one second to save the patch to EEPROM (`0x0600`).
USB MIDI and the JT-4000M MIDI socket set VCO1 pitch and trigger the gate envelope; CC 74
controls cutoff, CC 71 resonance, and CC 1 Chaos.

## Display

The left frame draws a live Lissajous phase attractor; the right shows the 8 glowing bits
of the live Rungler shift register, the 3-bit R-2R DAC cells, and the stepped Rungle CV
trace.
