# Corpsewall

One take, four players. A double and quad tracker for Akai MPC standalone. By Corpsesoniq.

```
         .-> voice 1 -> pan L
  in ----+-> voice 2 -> pan R   -> mix with dry -> out
         +-> voice 3 -> pan L'
         '-> voice 4 -> pan R'
```

## The idea

A wall of guitars is four passes of the same riff, hard-panned, that disagree slightly about
when each note starts and exactly what pitch it is. On a DAW you get that by asking the player
to do it again.

On an MPC you cannot. The riff was sampled or recorded once, so copying it to two tracks and
panning them sums straight back to the centre and buys you nothing.

## Why it is not a chorus

A chorus moves every voice continuously, on an LFO. Every note therefore gets the same
treatment, the movement is periodic, and the ear hears modulation.

Four real players differ per **note** and then hold roughly still inside it. The second
guitarist's pick lands four milliseconds late on this chug and two early on the next one, and
in between nothing oscillates.

So everything here hangs off a transient detector. On each pick attack every voice draws new
numbers and holds them until the next one.

| | Range | Why |
|---|---|---|
| Timing | 2–30 ms, re-rolled per note | The biggest cue by far. Independent per note, not a fixed offset |
| Pitch | up to 18 cents, drifting inside the note | Fretting pressure wanders. A bounded random walk, not an oscillation |
| Pick attack | level and brightness of the first ~20 ms | No two picks land the same |
| Tone | fixed per voice, never re-rolled | Stands in for a different amp and mic position each pass |

Fixing the tone per voice while re-rolling everything else is the part that matters. Real
players re-amp each take, so the character stays put while the performance moves.

## Controls

| Control | What it does |
|---|---|
| Spread | How far apart the players land. Under 8 ms reads as one thick guitar; past 30 it is a slapback |
| Drift | Fretting-hand wander, in cents. Past about 12 it stops sounding like players and starts sounding like a tape machine in trouble |
| Attack | How much the picking varies between them |
| Tone | How far the four rigs diverge from each other |
| Mix | Dry to full wall |
| Width | Stereo spread of the voices. On a Q-Link |
| Voices | Two takes or four |
| Mono | Momentary mono sum, for checking the collapse |
| Sense | How readily the detector re-rolls. On a Q-Link |
| Footswitch | Bypass. The cap shows pressed when on |

Output has no knob and lives on a Q-Link, with its value in the MPC's own popup.

## The lamp

The jewel in the middle is driven by the plugin and flashes on each detected pick. SENSE is
otherwise set blind: with this you can watch the detector and back the knob off until it stops
firing on ghost notes. It goes dark on bypass, which makes it the on light too.

## What was measured

Offline, against a synthetic palm-muted chug at 140 bpm, because the claims above are only
worth anything if the output matches them:

- **Drift stays inside the knob.** At 0% the measured pitch excursion is 0.00 cents. At 30%
  it is 5.50 against a stated limit of 5.40; at 100%, 18.27 against 18.00.
- **SENSE discriminates.** Wound down it re-rolls on accents only — 10 of 37 notes. Opened up
  it takes everything.
- **Mono costs about 2 dB**, and the worst case is the *tightest* setting: −3.82 dB at a
  spread of 0%, against −1.76 dB at 100%. Close offsets comb-filter in the audible band while
  wide ones are dense enough to average out. The tidy settings collapse hardest, which is why
  there is a mono button on the panel.
- **Sustained material holds still.** A held distorted chord in E, D or B re-rolls once in four
  seconds at every SENSE setting, while a distorted 16th-note chug re-rolls on all 38 notes.

Measuring also found three real faults, all fixed before release:

1. The original design glided each voice to its new timing target. Moving a read pointer 10 ms
   in the 28 ms it took to settle is a ~40% pitch excursion — a warble on every chug. It now
   uses two taps and a 9 ms crossfade, which moves timing with no pitch consequence and hides
   the swap under the attack that triggered it.
2. The four voices started at 9/16/23/30 ms, so they were already decorrelated before SPREAD
   did anything and voice four was a slapback. They now start together at 11–15.5 ms.
3. SENSE did nothing at any setting. A pure ratio detector is level-independent by design, so
   between notes the slow average decays to nothing and even a ghost note clears any threshold
   you like. It now also tests against a running peak.

Hardware found three more in 1.1.0, fixed in 1.2.0:

4. **Sustained distorted chords stuttered.** The detector compared a 1.5 ms envelope with a
   150 ms average, and a clipped chord is near a square wave whose every edge looks like a
   pick at that speed. A held E5 through high gain fired 128 times in four seconds, as fast as
   the 30 ms hold allowed, and every firing crossfaded every voice to a new timing: a granular
   smear that came and went with the material. The old test signals were clean sines, which
   is why it was never measured. The detector now compares the energy of the last 20 ms with
   the 20 ms before it; 20 ms is at least one cycle of a low B or drop A, so the edges average
   out.
5. **Voices could land before the dry.** SPREAD scatters wider than the base offset (12.6 ms
   round 11 ms at the default), so some draws were negative and were clamped to one sample,
   where the cubic read reached the oldest audio in the line. Draws now fold back off a 1 ms
   floor, and the drift walk is held at it.
6. **Bypass replayed stale audio.** Bypassed voices, and voices three and four in TWO mode,
   stopped writing to their lines, so coming back replayed whatever was playing when they
   stopped. They now keep listening, and the footswitch fades over about 10 ms instead of
   switching.

## How it is built

**The line.** Catmull-Rom cubic interpolation on the read. Linear interpolation is a lowpass
whose corner moves with the fractional part, so a drifting voice would also be quietly
wobbling in brightness.

**Denormals.** Every ringing state is flushed. On ARM a denormal multiply costs far more than
a normal one.

**Per block, not per sample.** Pan gains, filter coefficients and voice targets are all worked
out once a block. There are no transcendental functions in the sample loop.

## Building it yourself

Needs Akai's MPC Plugin Builder SDK. Drop `src/` into a plugin folder, build with the SDK's
`tools/build.py`, then `skin-src/make_skin.py` regenerates `skins/` from `art/`.

`test/wall_test.cpp` is the measurement harness that produced the numbers above:

```
c++ -O2 -std=c++17 test/wall_test.cpp -o wall_test && ./wall_test
```

It tests `src/wall.h` directly and copies the two parameter mappings out of `Corpsewall.cpp`
rather than sharing them, so if those are edited the harness has to follow — the numbers mean
nothing if it drifts out of step.

## Not done yet

- Tested on an MPC One Gen 2 (MPC OS 3.10.1) only. Gen1 devices get the armv7 build, which has
  not been run on hardware.

## Licence

MIT, see LICENSE. The artwork is Eric's own — `skin-src/art/ASSET-NOTES.txt` says where each
file came from. No third-party code is in this project at all.
