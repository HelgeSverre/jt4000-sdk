# MONO

MONO plays one note at a time from the touch keyboard, USB MIDI or the JT-4000M MIDI socket.
Three free-running oscillators feed a saturating mixer and a four-pole low-pass filter.
Hold **SELECT** and touch the second key for ROUND BASS or the eighth for DARK DRONE.
Play a note, then hold **SELECT** and press **ARP** to keep it sounding.

![MONO holding C3 on DARK DRONE](../../../docs/assets/shots/mono.png)

## Controls

| Control | Action |
|---|---|
| Touch keys | Play B2 to D4 on every page. The display shows the note after transpose, before oscillator tuning. |
| **CUTOFF**, **RESONANCE** | Control the filter on every page. The small curve follows the modulated cutoff. The value on the FILTER page shows the base setting. |
| **SELECT** | Turn to browse (`>`), tap to edit (`*`), turn to change, tap to finish. Hold for shortcuts. |
| **SELECT** + key | Select patch 1–16, counting all keys from the left. The key stays silent until lifted. |
| **SELECT** + **ARP** | Toggle drone latch. With no keys down, latch starts the last note played, or C3 before the first note. |
| **SELECT** + **OSC** | Panic. Clear all notes, latch, sustain, bend and modulation wheel. Lift any keys still down before playing again. |
| **SELECT** + **SETTINGS** | Hold both for 1 s to save the current slot and global settings. Release either while the bar counts down to cancel. |

| Page button | Items in order |
|---|---|
| **OSC** | Oscillator 1–3, wave, level, octave (−2 to +2), coarse (±12 semitones), fine (±50 cents), square pulse width (10–90 %) |
| **LFO** | Wave, rate (0.05–20 Hz), pitch depth (0–100 cents), cutoff depth (0–4 octaves), pulse width depth (0–40 percentage points) |
| **FILTER** | Cutoff (20 Hz–12 kHz), resonance (0–127), envelope amount (±6 octaves), attack, decay, sustain, release, keyboard tracking (0–100 % relative to C3), DIGITAL or ANALOG |
| **AMP** | Attack, decay, sustain, release, drive, noise, velocity to volume, velocity to cutoff (up to 3 octaves) |
| **ARP** opens PLAY | Latch, glide (0–2000 ms), glide on LEGATO or ALWAYS, LAST/LOW/HIGH priority, SINGLE/MULTI trigger |
| **SETTINGS** | Patch, MIDI receive channel (OMNI or 1–16), transpose (±24 semitones), master volume |

Both envelopes have 1 ms–5 s attack, 1 ms–10 s decay and release, and 0–100 % sustain.
Decay and release times describe a 95 % change. SINGLE keeps both envelopes running
between overlapping notes. MULTI starts a new attack from each envelope's current level
on every note-on. Releasing a note restores the highest-priority held note. Glide moves
at a constant rate in semitones over the selected time. ALWAYS also glides between
separate notes.

SOFT DRONE starts with 80 ms of glide and DARK DRONE with 125 ms. For an instant
pitch change, press **ARP**, choose **Glide** and set it to 0 ms.

DIGITAL runs the 24 dB/octave ladder at 64 kHz and holds the analog filter open.
ANALOG bypasses the ladder. The main loop sends the same modulated cutoff position
and resonance to the physical filter after the DAC. Its response and tuning depend on
the hardware. Both filters can self-oscillate. MONO turns down analog resonance after
the amp release and on panic because the analog filter follows the amp.

## Patches and storage

| Key | Patch | Key | Patch |
|---|---|---|---|
| 1 | INIT | 9 | DETUNED |
| 2 | ROUND BASS | 10 | WARM TRI |
| 3 | SUB | 11 | PWM BASS |
| 4 | FAT SAW | 12 | GLIDE LEAD |
| 5 | RESO BASS | 13 | REED |
| 6 | ACID LEAD | 14 | PLUCK |
| 7 | SOFT DRONE | 15 | FIFTH |
| 8 | DARK DRONE | 16 | DUST |

Edits stay in RAM when switching patches. Save each edited patch separately. Saving
also stores the selected slot, MIDI channel, transpose and volume. Latch always starts
off. After recall, a CC or a SELECT edit, the affected filter knob takes over once it
moves about 90 of its 4095 counts.

Each patch uses one 64-byte page at SDK store offsets `0x3000`–`0x33FF` with tags
`MN1A`–`MN1P`. Global settings use `MNS1` at `0x3400`. The SDK checks the tag, size
and checksum. An invalid record or out-of-range field restores that slot's factory
values or the global defaults. Only an explicit save writes EEPROM. The sound continues
while a save briefly pauses input polling during each record write.

## MIDI input

Both inputs accept note-on, note-off, velocity-zero note-off and 14-bit pitch bend
(±2 semitones). Each repeated note-on needs a matching note-off. Sustain applies to
the sending port and channel. The two inputs share bend and wheel settings. MONO
sends no MIDI. The JT-4000M socket is input only.

| CC | Parameter |
|---|---|
| 1, 5, 7 | Extra vibrato (up to 50 cents), glide time, volume |
| 16, 17, 18 | OSC1, OSC2, OSC3 level |
| 20, 21, 22 | OSC1, OSC2, OSC3 octave |
| 24, 25, 26 | OSC1, OSC2, OSC3 wave (saw, square, triangle, sine) |
| 28, 29 | LFO to cutoff, LFO to pulse width |
| 30, 31 | Drive, noise |
| 47, 48, 49 | Filter envelope amount, key tracking, filter mode (digital, analog) |
| 54 | LFO wave (sine, triangle, square, random steps) |
| 64, 65 | Sustain pedal, glide mode (legato, always) |
| 70, 71, 72, 74 | LFO to pitch, resonance, LFO rate, cutoff |
| 81–84 | Amp attack, decay, sustain, release |
| 85–88 | Filter attack, decay, sustain, release |
| 89, 90 | Velocity to volume, velocity to cutoff |
| 102, 103 | Priority (last, low, high), trigger (single, multi) |
| 111, 112, 118 | OSC1, OSC2, OSC3 fine tune |
| 113, 114, 119 | OSC1, OSC2, OSC3 pulse width |
| 115, 116, 117 | OSC1, OSC2, OSC3 coarse tune |
| 120, 123 | Panic at any value |

CC values span 0–127. Switches change at 64. Lists divide the range into equal
bands in the order shown. Bipolar controls centre at 64. Cutoff, LFO rate and
envelope times use exponential scales. Glide uses a squared scale (64 gives 500 ms).

## Testing

Run from `sdk/`.

```sh
make APP=mono
make APP=mono host
uv run --with numpy examples/mono/test.py
uv run --with unicorn ../tools/emu.py build/mono/mono.bin --ms 3000 --kb 0020 --wav build/mono/a3.wav
uv run --with unicorn ../tools/emu.py build/mono/mono.bin --board m --ms 3000 --script "500 midi=902d7f; 1200 midi=90397f; 1800 midi=803900; 2400 midi=902d00" --wav build/mono/din.wav
```

Tested in the simulator on both board settings and in the window. MONO played on
a JT-4000 Micro and appeared as the USB MIDI port `JT-4000 SDK`. The JT-4000M
MIDI socket has only been tested in the simulator.
