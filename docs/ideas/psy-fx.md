# Oldschool psytrance, goa and weird 2000s FX ideas for the JT-4000

Research notes mined from 1990s–2000s producer forums (KVR Audio, Psynews, Isratrance,
Sound On Sound, Audiofanzine), open-source plugin docs, and DSP papers, filtered for what
fits the JT-4000's STM32G431 (170 MHz FPU, 32 KiB RAM, 32 kHz mono DAC into a real
self-oscillating analog lowpass filter, 16 touch keys, 6 buttons, encoder, 2 knobs,
128×32 OLED).

## Obscure 2000s psy/goa DSP recipes

### 1. Sub-octave FM → resonant bandpass → overdrive (darkpsy bubbling & electricity)
- **Sources**: KVR Audio Cybernetika z3ta+ darkpsy tutorial (`t=204363`), KVR darkpsy
  bubbling rule (`t=394624`), KVR hi-tech 2-op sub-octave FM (`t=432360`).
  - https://www.kvraudio.com/forum/viewtopic.php?t=204363
  - https://www.kvraudio.com/forum/viewtopic.php?t=394624
  - https://www.kvraudio.com/forum/viewtopic.php?t=432360
- **DSP**: Modulator sits 2 octaves *below* the carrier (or sweeps down into 5–40 Hz
  sub-audio). Sweeping the modulator pitch with an exponential envelope or S&H creates
  wet darkpsy "bubbles"; running into a 12 dB resonant bandpass + intentional aliasing /
  hard clip feeds straight into the JT-4000's real analog lowpass filter.
- **Cost**: ~0 B RAM, <10% CPU.

### 2. Cascaded allpass phase dispersion (psy laser / slinky / transient smear)
- **Sources**: Parker & Välimäki spring-reverb dispersion papers (DAFx-08, DAFx-09,
  EURASIP 2011); DSP StackExchange; Kilohearts Disperser.
  - https://dafx.de/paper-archive/2008/papers/dafx08_36.pdf
  - https://www.dafx.de/paper-archive/2009/papers/paper_84.pdf
  - https://acris.aalto.fi/ws/portalfiles/portal/13004391/art_10.1155_2011_646134.pdf
  - https://dsp.stackexchange.com/questions/46221/real-time-implementation-of-cascaded-all-pass-filters-from-given-transfer-functi
- **DSP**: Cascade 16–48 identical 1st-order allpass filters `H(z) = (a + z^-1) / (1 + a z^-1)`
  (or stretched `z^-K`). Magnitude stays flat while group delay piles up near the corner
  frequency: a 1-sample click or sub-audio pulse train turns into a downward sci-fi
  "pew / slinky" laser chirp with no pitch oscillator. Adding feedback around the chain
  produces metallic spring-tank spirals.
- **Cost**: 128 B RAM (32 stages), ~200 FPU ops/sample.

### 3. Bode Hilbert frequency shifter inside a feedback delay (endless barberpole spiral)
- **Sources**: Valhalla DSP frequency shifting note; Modcan Bode reference; KVR Shpongle
  FX breakdown (`t=179967`); Psynews classic Goa FX (`topic/76165`).
  - https://valhalladsp.com/2009/05/18/frequency-shifting-10-years-later/
  - https://www.modcan.com/amodules/freqshifter.html
  - https://www.kvraudio.com/forum/viewtopic.php?t=179967
  - https://www.psynews.org/forums/topic/76165-classic-goa-trance-bassesleadsfx-recreated-in-modern-software/
- **DSP**: Split audio through two parallel 4-stage allpass Hilbert networks (90° phase
  difference), multiply by quadrature `(cos, sin)` at shift `Δf`, and take `I ± Q` inside
  a 16 kHz delay feedback loop (with HPF + LPF + softclip inside the loop). Each repeat
  shifts linearly by `±Δf` Hz (`f + Δf`, `f + 2Δf`, ...), creating infinite rising or
  falling metallic spirals from any click or zap.
- **Cost**: ~12 floats + 8 KiB delay buffer at 16 kHz (~250 ms).

### 4. DestroyFX Buffer Override & Infected Mushroom "I Wish" micro-loop freezer
- **Sources**: Simon Posford in *Sound On Sound* ("Younger Brother", asking for a
  hardware Buffer Override); DestroyFX docs & source; Erez Eisen in *Audiofanzine*
  ("Infected Mushroom Sound Alchemy").
  - https://www.soundonsound.com/people/younger-brother
  - https://destroyfx.org/docs/bufferoverride.html
  - https://github.com/sophiapoirier/destroyfx
  - https://en.audiofanzine.com/sound-technique/editorial/articles/infected-mushroom-sound-alchemy.html
- **DSP**:
  - **Buffer Override**: capture a forced sub-buffer every `N` samples and repeat a
    fraction (`N / divisor`) with short smoothing; LFO/S&H on `divisor` and `N` yields
    unpredictable robotic ratchets and pitched buzzes.
  - **I Wish micro-looping**: freeze the last `round(Fs / note_hz)` samples of a live
    synth/noise/speech stream and loop them at the pitch of the held touch key, followed
    by overdrive so splice edges become harmonic grit.
- **Cost**: 4–8 KiB ring buffer (`int16_t`).

### 5. Sub-audio pulse pinging, audio-rate filter FM, and filter-wavefolder-filter sandwich
- **Sources**: Sound On Sound *Synth Secrets*; KVR Erez Eisen lead recipe (`t=137473`);
  Sherman Filterbank review; Nord Modular WaveWrapper.
  - https://www.soundonsound.com/techniques/responses-resonance
  - https://www.kvraudio.com/forum/viewtopic.php?t=137473
  - https://www.soundonsound.com/reviews/sherman-filterbank
  - https://www.nordkeyboards.com/legacy-products/nord-modular/
- **DSP**:
  - **Frog / psy-fart / zipper**: drive a 5–30 Hz sub-audio saw/pulse into a near-self-oscillating
    bandpass or lowpass swept by an envelope or S&H.
  - **Accelerating bouncing-ball LFO**: exponential envelope sweeps an LFO from 3 Hz up
    into 80 Hz audio-rate AM/FM.
  - **Wavefolder sandwich**: digital resonant SVF → `sin(drive * x)` wavefolder → the
    JT-4000's real analog resonant lowpass filter for vocal "yow-yow" squelches.
  - **Sample-rate aliasing X-sweep**: sweep a resonant ping down past `f_crush / 2` in a
    zero-order-hold decimator so the folded Nyquist alias sweeps upward against it.
- **Cost**: ~0 B RAM.

### 6. Cult 2000s weird synths and hardware boxes worth mining
- **Rob Hordijk Benjolin / Rungler** (https://macumbista.net/?p=2697): two wide-range
  VCOs + comparator PWM + 8-bit XOR shift register whose 3-bit R-2R DAC ("Rungle CV")
  cross-modulates both VCOs and the analog filter cutoff — deterministic chaos that locks
  into glitchy alien acid loops and R2-D2 chatter.
- **Majken Chimera** (https://www.kvraudio.com/product/chimera_by_majken): zero
  oscillators — white noise into 3 pitch-tracked ultra-resonant bandpass filters for
  ghostly psytrance wind/chords.
- **xoxos Fauna / Oscine Tract / Synsect** (https://www.kvraudio.com/product/fauna-by-xoxos,
  https://www.kvraudio.com/product/sounds-of-nature-by-xoxos): 5-segment Kelly-Lochbaum
  vocal tract + mass-spring glottis (alien forest creatures) and impulse-clocked chitin
  resonators (insect swarms).
- **E-mu Morpheus Z-Plane** (https://www.vintagesynth.com/e-mu/morpheus): 7 cascaded
  2-pole biquads (14-pole filter) trilinearly morphing across 8 alien/vowel/comb corners
  of a 3D cube.
- **Sonic Charge Synplant** (https://soniccharge.com/public/Synplant%20User%20Guide.pdf):
  compact FM/VA genome where 16 touch keys audition 16 mutated branches radiating from a
  seed, and any branch can be planted as the next generation's parent.
- **Ohm Force Frohmage / Ohmygod!** (https://www.kvraudio.com/product/frohmage-by-ohm-force,
  https://www.kvraudio.com/product/ohmygod-by-ohm-force): 15 delay-staggered parallel
  bandpass ridges and MIDI pitch-tracked feedback comb.
- **DestroyFX Geometer & Transverb / Tobybear MadShifta / Alesis Bitrman**
  (https://destroyfx.org/docs/geometer.html, https://plugins4free.com/plugin/1569,
  https://catalinbread.com/blogs/catalinbread-cabinet/alesis-bitrman): waveform-landmark
  polygonizer, dual-head variable-speed tape delay, pitch-shifter-in-feedback-loop
  (*Crystals* waterfalls), and re-orderable digital mangler.
- **Clocked LFSR / Atari TIA pitched noise** (`t=257191`): variable-clock 4–9 bit LFSR
  sweeping from metallic digital buzz to alien gargle.
  - https://www.kvraudio.com/forum/viewtopic.php?t=257191

## Firmware concepts

Built so far as `sdk/examples/<name>`: `zapbox`, `rungler`, `override`, `bioswarm`, `spore`. Not built: `zcube`.

### zapbox: Pocket 2000s Psy/Goa FX & Alien Chatter Machine

- Combines the signature 2000s Isratrance/KVR psy-FX toolkit in one playable box:
  **Sub-Octave Darkpsy FM** (Cybernetika/Parvati bubbling), **24-stage Allpass Laser
  Disperser**, **Sub-Audio Pulse / Filter-Ping Frog & Fart**, **Bouncing-Ball
  Accelerating LFO**, **Clocked LFSR Pitched Noise**, **Wavefolder Sandwich**, and a
  **Bode Hilbert Frequency-Shifter Spiral Delay** at 16 kHz feeding the real analog
  filter.
- 16 touch keys fire 16 curated/editable FX triggers or play pitch-tracked FM/comb
  squelches; hold `ARP` for a meta-S&H darkpsy/forest chatter generator; OLED shows a
  live oscilloscope + laser/spiral trace.

### rungler: Pocket Rob Hordijk Benjolin + Disperser Chaos Box

- Oversampled dual VCO + comparator PWM + 8-bit XOR shift-register Rungler feeding the
  JT-4000's real self-oscillating analog lowpass filter (plus optional 24-stage
  allpass laser disperser).
- Touching any of the 16 keys flips/injects bits into the live shift register or jumps
  between locked chaotic attractors; OLED shows the live 8-bit shift-register strip +
  Lissajous phase scope.

### override: Pocket DestroyFX Buffer Override + "I Wish" Micro-Loop Freezer

- Answers Simon Posford's 2007 *Sound On Sound* wish for a hardware Buffer Override,
  fused with Infected Mushroom's pitch-quantized micro-looping and DestroyFX Geometer.
- Internal acid/FM/noise/drum source feeds a live 8 KiB ring buffer; holding touch keys
  either freezes and plays the audio buffer at that key's exact pitch (`I WISH` mode)
  or triggers live Buffer Override stutters, tape-stops, reverses, and Hilbert spirals.

### bioswarm: Alien Forest & Insect Physical Modeler

- Inspired by xoxos *Fauna* / *Synsect* + Majken *Chimera*: 5-segment Kelly-Lochbaum
  creature throat + mass-spring glottis, impulse-clocked insect chitin resonator, and
  noise-only triple resonant bandpass, routed into a Bode frequency shifter and the
  real analog filter.
- OLED animates the flexing 5-segment creature vocal tract.

### spore: Genetic Pocket Synplant

- Compact 2-op FM + phase-distortion + feedback-comb + allpass-disperser genome.
- All 16 touch keys audition 16 genetic mutations around a central seed; `SELECT`
  grows/mutates outward; hold a button + key to plant that mutant as the new parent
  seed; OLED draws the 16-branch pixel organism growing in real time.

### zcube: 14-Pole Morphing Z-Plane & Frohmage Filter Synth

- Saw/VPM/Noise/LFSR exciter into 7 cascaded 2-pole biquads interpolating across 8
  alien/vowel/comb/acid filter corners in 3D + 24-stage allpass disperser + real
  analog filter.
- OLED draws a rotating 3D wireframe cube with live cursor and filter curve.
