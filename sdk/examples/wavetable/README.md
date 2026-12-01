# Wavetable

A four-voice polyphonic wavetable synthesizer with 16 Virus TI and Virus C wavetables (16 frames × 56 harmonics each) and a real-time 3D visualization on the OLED display.

![Wavetable running on the JT-4000 Micro](../../../docs/assets/shots/wavetable.png)

## Sound engine

- **Wavetables**: 16 tables in `tables.h` (`HARMONIC`, `DRAWBARS`, `SINERIDR`, `OCTAVIUS`, `FILTSQR`, `FORMANT`, `THROATY`, `LIQMETAL`, `WATRFONE`, `ROBOTWAR`, `METLGURU`, `FM GRIT`, `VC WARM`, `VC PULSE`, `VC VOCAL`, `VC BELL`). Each wavetable is synthesized into two RAM tables when selected: 128 samples with all 56 harmonics for notes below 460 Hz, and 64 samples with harmonics 1..16 for higher notes.
- **Voices**: four polyphonic voices, each with dual detuned wavetable oscillators, phase warp, a -1 octave sine sub-oscillator, an amp ADSR, and a morph envelope.
- **Effects**: 256 ms delay and reverb running at 16 kHz before the synth's analog filter.
- **Storage**: one patch slot saved in EEPROM (`jt_store_save`).

## 3D display views

Tap **SELECT** on any page to cycle between three 3D views:

- **TERRAIN**: perspective wavetable mountain range with front-to-back hidden-line removal; the active morphed slice is drawn bold as it moves through the table.
- **ORBIT**: continuously rotating 3D wireframe mesh of the wavetable surface with a highlighted live morph ribbon.
- **SPECTRUM**: 16 extruded 3D harmonic towers driven by the active frame's harmonics 1..16.

A cursor dot along the bottom row shows the live morph position. A 3×3 square in the top-right corner shows when **Hold** is active.

## Controls

Press one of the six panel buttons to open its page (its light stays lit). A knob takes over a page's parameter once moved by about 90 counts from where it stood when the page opened.

| Page | Left knob (CUTOFF) | Right knob (RESO) | SELECT turn |
|---|---|---|---|
| **OSC** | Morph position (0..100 %) | Phase warp & detune (0..100 %) | Wavetable (16 tables) |
| **LFO** | LFO rate (0.05..14 Hz) | LFO to morph depth (0..100 %) | LFO wave (`SINE`, `TRI`, `SQR`, `RAND`) |
| **FILTER** | Analog cutoff | Analog resonance | Envelope to morph (-100..+100 %) |
| **AMP** | Attack | Release | Octave (-2..+2) |
| **ARP** | Arpeggiator tempo (60..180 BPM) | Sub-oscillator level (0..100 %) | Arp mode (`OFF`, `UP`, `DOWN`, `U-D`, `RAND`) |
| **SETTINGS** | Delay mix | Reverb mix | Factory preset (8 patches) |

Global gestures (same on every page):

| Control | Does |
|---|---|
| **Touch keys** | Play four voices (B2..D4), or feed the arpeggiator when ARP mode is on |
| **SELECT tap** | Cycle 3D view (`TERRAIN`, `ORBIT`, `SPECTRUM`) |
| **SELECT + ARP** | Toggle Hold / Latch |
| **SETTINGS + SELECT** (hold 1 s) | Save current patch to EEPROM |
| **USB MIDI / MIDI socket** | Note on/off, pitch bend, CC 1 (morph), CC 74 (cutoff), CC 71 (resonance); keyboard notes send out over USB MIDI |

## Build and flash

```sh
just flash wavetable     # build and flash to the synth
just host wavetable      # run in the desktop window
```
