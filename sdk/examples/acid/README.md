# acid: a bassline machine

One bass line in the manner of the TB-303, with a kick and a hat to play against. 16 steps
on the 16 keys, 16 patterns, each with its own bass sound. It starts playing at power-on,
saves to the synth's EEPROM, and follows MIDI clock over USB or the JT-4000M's MIDI socket.

```sh
make APP=acid flash
```

## The six buttons choose what the keys edit

| Button | The keys | Hold a step and turn SELECT |
|---|---|---|
| NOTE (OSC) | A note here or not | Its pitch, C to C |
| ACCENT (LFO) | Accent on / off | |
| SLIDE (FILTER) | Slide into the next note on / off | |
| OCTAVE (AMP) | Normal, up, down | |
| KICK (ARP) | A kick here or not | Soft, normal, accent |
| HAT (SETTINGS) | A hat here or not | Soft, normal, open |

## The knobs

With nothing held they are the bass filter's CUTOFF and RESONANCE. Hold a button and they
become that button's pair; the display names them and shows their values.

| Hold | CUTOFF knob | RESONANCE knob |
|---|---|---|
| OSC | Tune | Wave: saw or square |
| LFO | Env mod | Decay |
| FILTER | Accent | Slide time |
| AMP | Drive | Echo |
| ARP | Kick tune | Kick length |
| SETTINGS | Hat tone | Hat length |

A knob does nothing after a button is pressed or let go until you move it.

## Other controls

| Control | Does |
|---|---|
| Hold OSC, touch a key | One of 16 bass sounds for this pattern (all ten bass settings at once) |
| Hold AMP, touch a key | Transpose the line. The C key plays it as written; the keys above it are 1 to 14 semitones up, the lowest key (B) is 1 down |
| Hold SETTINGS, touch a key | The MIDI channel, 1 to 16. The same key again: every channel |
| Hold a button, turn SELECT | Right: change that part of the line at random, one change per click. Left: undo, up to 32 back |
| Hold a button, hold SELECT | Clear that part of the line. The display counts down a second; letting go cancels |
| SELECT tap | Play / stop |
| SELECT turn | Tempo, 60 to 200 |
| Hold SELECT, touch a key | Go to that pattern at the end of the bar |
| Hold SELECT, turn | Swing |
| Hold SELECT, press FILTER | Digital filter / analog filter |
| Hold SELECT, press ARP or SETTINGS | Mute the kick or the hat |
| Hold SELECT, press OSC | Copy this pattern, with its sound |
| Hold SELECT, hold LFO | Paste the copy over this pattern, or over the pattern just chosen when it has not begun yet. The display names both and counts down a second; letting go cancels |
| Hold SELECT, hold AMP | Save every pattern and setting. The display counts down a second; letting go cancels |
| Hold SELECT alone while switching on | Factory reset: the factory patterns and settings, saved. The display counts down 2 s; letting go cancels |

Holding SELECT shows the pattern, the transposition, the tempo (`BPM`, or `EXT` under MIDI
clock), swing, which filter is in use, and `UNSAVED` while a pattern or its sound differs
from what is saved. Holding OSC, AMP or SETTINGS shows the sound, the transposition or the
MIDI channel in the top right corner. Patterns 1 to 8 are filled in at first; 9 to 16 are
empty.

To fill a pattern with a variation of another: go to the one to copy, hold SELECT, press
OSC, touch the key of the empty one, and hold LFO.

## Each pattern has its own sound

The knobs, MIDI CCs and OSC + a key change the sound of the pattern that is playing. Going
to another pattern brings its sound with it, at the end of the bar. The knobs then do
nothing until they are moved.

## Saving

Nothing is saved until you save: hold SELECT, then hold AMP for a second. What is saved:

- all 16 patterns, each with its bass sound;
- tempo, swing, the kick and hat mutes, the filter type, the kick and hat knob settings;
- the MIDI channel;
- the pattern playing, which plays at the next power-on.

The transposition is not saved. A save writes only the patterns that changed, about 0.1 s
each. The display and buttons stop meanwhile; the sound and the MIDI clock carry on. Each
pattern is a record of its own (48 bytes, 5 of them spare for later settings) in the 24 KiB
the stock firmware does not use (`jt_store_*`), so the stock presets are left alone, and a
write cut short by switching off loses that one pattern, not the others.

The factory reset needs SELECT and no other button. When the LED/key chip does not answer,
all its buttons read as held, and the first readings after power-on can show the same; with
SELECT alone as the test, neither can reset the synth.

## MIDI

Over USB and, on a JT-4000M, its MIDI socket. Notes and CCs are taken on the MIDI channel
(hold SETTINGS, touch a key), which at first is every channel. Clock, start, stop and
continue have no channel.

| Message | Does |
|---|---|
| Clock (F8) | While ticks arrive, acid follows them: a step every 6 ticks, and the tempo, gate lengths, slides and echo from the time between them. SELECT turn no longer sets the tempo |
| Start (FA) | From step 1 of the bar, at the next tick. With no clock: from step 1 at acid's own tempo, 0.1 s later |
| Stop (FC) | Stops and silences the bass, with or without a clock |
| Continue (FB) | From where it stopped |
| Song position (F2) | The step the next tick plays |
| Note on | Transposes the line; it stays transposed after the note ends. Middle C (60) plays the line as written, up to two octaves either way |
| CC 74, 71 | Cutoff, resonance |
| CC 47, 86 | Env mod, decay |
| CC 16, 5 | Accent, slide time |

Under a clock:

- When ticks arrive with no Start, acid stops and waits. The display says `MIDI CLOCK
  WAITING`, then shows dots along its bottom line until acid starts.
- SELECT tap makes acid quiet. It keeps the master's place in the bar (the line under the
  steps goes on moving, 2 pixels wide), and the next tap brings it back at that place. Start
  and Continue bring it back too.
- A master that sends no Start, Continue or song position gives no place in the bar. SELECT
  tap then starts acid from step 1 at the next tick, and the next tap stops it.
- Half a second without a tick stops acid, and the display says `MIDI CLOCK GONE`. SELECT
  then plays it at its own tempo again.
- A clock that begins up to 2 s after its Start is followed from its first tick.
- MIDI is read every 2 ms, so a step sounds at most 2 ms after its tick.
- Swing still works: the even steps fall on the clock, the odd steps that part of a step later.
- The tempo is measured over a beat of ticks and smoothed, and the echo's length changes
  only when the tempo has moved by 2 %. Following each tick's measure moved the delay by
  1.5 ms up to 42 times a second under an even clock, which crackled in the echo.

Either way:

- A knob whose setting a CC moved does nothing until it is moved again, so a knob does not
  pull the setting back.
- acid sends no clock. The JT-4000M's socket is input only; nothing is sent over USB either.
- A JT-4000 Micro has no socket: the clock must come over USB, from a computer or a USB host.

## How the bass sound is made

- **Tune** moves the line up to an octave either way. Within 6 cents of a semitone it is
  that semitone, so every sound is in tune with other instruments until the knob says
  otherwise. Sounds 7 and 8 are an octave down and up; sound 14 is three semitones down.
- **Accent** makes a note louder, opens the filter further, and gives it a short fixed
  decay. Accents in a row add up, each opening the filter more than the last.
- **Env mod** sets how far the envelope sweeps the filter: 0.7 octaves at the bottom of the
  knob, 4.5 at the top. The sweep starts above the cutoff knob's setting and ends below it.
- **Decay** is the time the envelope takes to fall to a tenth: 0.2 to 2.5 s. A note without
  a slide sounds for about half a step, so decay is heard most on slides and at slow tempos.
  Accented notes ignore it: they always take 0.2 s.
- **Slide** holds the note through to the next one and glides the pitch there, with no
  new attack and no restart of the envelope.
- **The filter** is the 303's diode ladder, run at four times the sample rate, with a
  high-pass in the resonance path that keeps the resonance off the lowest notes. At the top
  of the knob it rings but does not sing by itself. The equations and the envelope's figures
  come from [Open303](https://github.com/RobinSchmidt/Open303) by Robin Schmidt (MIT; the
  licence is in `ladder.h`). The envelope moves the filter 2000 times a second.
- **Level** falls slowly over a held note and follows the filter envelope in part, so a note
  starts with a knock. Drive comes after it, like a distortion pedal after a 303.
- **Analog filter mode** bypasses the ladder and drives the synth's own analog filter with
  the same envelope, 500 times a second. The kick and hat go through it too, because the
  synth has one filter, at the output. How fast it follows the envelope depends on the
  hardware.
