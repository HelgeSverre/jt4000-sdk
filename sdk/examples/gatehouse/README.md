# gatehouse: gated-reverb drum and stab box

Eight synthesized drums and eight chord stabs, each with its own send into a long, dense
reverb. A gate on the reverb's output opens on every hit, holds, then closes, so the tail
is cut off instead of fading out: the big 80s snare and tom sound. The display draws the last
second: what the gate lets through (solid), the tail it cut (dots) and the gate (dashed line).

![gatehouse](../../../docs/assets/shots/gatehouse.png)

```sh
just flash gatehouse      # or: just host gatehouse
```

It starts playing a beat; tap **ARP** to stop it.

## Controls

| Control | Does |
|---|---|
| Touch keys 1–8 | Kick, snare, clap, rim, low tom, mid tom, high tom, hat |
| Touch keys 9–16 | Chord stabs in A minor (Am C Dm Em F G Am E); held, they sustain |
| **CUTOFF**, **RESONANCE** | Analog filter (after a page, once moved) |
| Hold **FILTER** + **CUTOFF** / **RESONANCE** / **SELECT** turn | Reverb **decay** / **damp** / **mix** |
| Hold **AMP** + **CUTOFF** / **RESONANCE** / **SELECT** turn | Gate **hold** / **release** / **depth** |
| Hold **AMP** + key 1 / 2 / 3 | Gate shape `FLAT` / `NONLIN` / `REVERSE` |
| Hold **AMP** + key 4 | Hold locked to tempo (1/32 to 1/2 note) or free (20–790 ms) |
| Tap **ARP** | Beat on / off |
| Hold **ARP** + key 1–4 | Beat: `POP`, `HALF`, `ELECTRO`, `TOMS` |
| Tap **OSC** | Gate key: `HIT` (each hit opens the gate) or `FOLLOW` (the send level does) |
| **SELECT** turn | Tempo, 60–180 BPM |
| **SELECT** press | Gate on / off: compare with the plain reverb (SETTINGS lights while off) |
| Hold **SETTINGS** + press **SELECT** | Save all settings |
| USB MIDI / MIDI socket | General MIDI drum notes (35–50); other notes play a stab |

While FILTER, AMP or ARP is held, the display shows that page's values. A knob changes
nothing after a page opens or closes until it has moved a little, so returning to the
filter does not make the cutoff jump.

Lights: OSC is lit in `FOLLOW` mode, ARP while the beat plays, LFO flashes on every hit that
opens the gate.

## The sound

| Part | How |
|---|---|
| Send | Fixed per drum, as on a mixing desk: snare, clap and toms full, rim half, kick a little, hat none; stabs 0.6 |
| Reverb | `jt_reverb_t` at 16 kHz, decay mapped to the long end |
| Gate | `jt_gate_t` on the wet signal only. In `HIT` mode the snare, clap, rim, toms and stabs open it; the kick and hat do not, so 8th-note hats do not hold it open |
| Shapes | During hold, `FLAT` stays open, `NONLIN` sags to 30 %, `REVERSE` swells from 15 % |
| Depth | 1 closes the gate fully; lower values leave part of the tail |

Settings are saved at EEPROM offset `0x0600` with tag `GHS1`.
