# spore: genetic pocket Synplant

A living alien botanical synthesizer driven by a 16-float DNA genome (2-op FM with
sub-octave darkpsy bubbling, phase-distortion/wavefolder, clocked LFSR grit, bipolar pitch
envelope, saturating comb resonator, 16-stage allpass laser disperser, morphing SVF, alien
LFO/S&H, and 16 kHz reverb into the real analog filter).

In **GROW** mode, the 16 touch keys sprout 16 genetic mutations around a central Seed DNA;
planting any branch makes it the parent of the next generation. Switch to **PLAY** mode to
perform your bred organism polyphonically (3 voices).

```sh
make APP=spore flash
```

## Main play controls

| Control | Does |
|---|---|
| 16 touch keys (**GROW**) | Audition mutated branch 1–16 (`seed + growth * mut[k]`) |
| 16 touch keys (**PLAY**) | Perform the bred Seed DNA polyphonically (3 voices) across the selected scale |
| **SELECT** turn | Growth radius (`0%`..`100%`): grow or retract all 16 tendrils in real time |
| **SELECT** tap | Audition the central unmutated Seed |
| **CUTOFF**, **RESONANCE** | Hardware analog lowpass filter (full self-oscillation range), once moved |

## The six panel buttons

| Button | Tap | Hold + touch keys | Hold + **CUTOFF** / **RESONANCE** | Hold + **SELECT** turn |
|---|---|---|---|---|
| **OSC** | **MUTATE** (reroll 16 branch directions, keep seed) | **PLANT** that branch as the new seed (`GEN++`) | Seed FM depth / pitch sweep | Seed FM ratio |
| **LFO** | Next starter spore (`LASER`, `BUBBLE`, `ALIEN`, `GOA`, `SWARM`, `CRYSTAL`, `ACID`, `VOID`) | Keys 1–8 pick starter spore | Seed comb & disperser / LFO warble | Cycle starter spore |
| **FILTER** | Toggle Disperser / Reverb FX boost | — | Reverb mix / reverb size | Scale (`HIJAZ`, `MINOR`, `PENTA`, `CHROM`) |
| **AMP** | Toggle `GROW` (16 mutant branches) vs `PLAY` (keyboard) | — | Global decay / looping envelope | Octave (`-1`..`+1`) |
| **ARP** | Toggle Spore Arp (cycles mutant branches or notes) | Keys 1–6 pick arp pattern | Arp pattern / gate length | Tempo (70–165 BPM) |
| **SETTINGS** | **UNDO PLANT** (4-level parent undo stack) | — | — | — |

Hold **SETTINGS** and hold **SELECT** for one second to save the bred seed and generation
to EEPROM (`0x0C00`). USB MIDI and the JT-4000M MIDI socket play the bred Seed DNA
polyphonically; CC 74 controls cutoff, CC 71 resonance, and CC 1 growth radius.

## Display

Draws a glowing alien spore organism at the center of the OLED with 16 radiating tendrils
that grow and retract with the Growth Radius and pulse with live audio when triggered.
