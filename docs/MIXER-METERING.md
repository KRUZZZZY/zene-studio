# Mixer metering: ballistics, the Selected filter, live input meters and the phase view

**Lane:** `050/feat-meters` (worktree `zene-feat-meters`), based on `0.5.0/ui-train` @ `6d1a1143d`.
**Backlog rows:** MX-128, MX-005, MX-134, MX-137 (`plans/BACKLOG-050-FEATURES.md` in the program root).
**Tests:** `tests/src/gui/MixerMeteringTest.cpp` (the real application, offscreen) and the socket checks
added to `tests/control-mixing-routing.py` (`ControlMixingRouting`). What none of it does is in
`docs/KNOWN-LIMITATIONS.md`, section "0.5.0 L08 metering".

## 1. MX-128 — meter ballistics

Before this lane the meter's *scale* was a view option but its *ballistics* were constants: the bars
fell by 1.25 per 60 Hz tick in two places (`MixerView::updateFaders` and
`mixerviewoptions::feedMeter`) and the peak line held for a fixed 1500 ms inside `Fader::setPeak`.

Now both are view options beside the others, set by `window.mixer_view`, kept in the config file
(`ui/mixerview`) and offered in the mixer's **Mixer View** menu (**Meter Fall-Off**, **Peak Hold**):

| option | values | default |
|---|---|---|
| `meter_falloff` | `fast` (1.25 per tick, about 116 dB/s), `medium` (about 26 dB/s), `slow` (about 12 dB/s, a peak programme meter's 20 dB in 1.7 s) | `fast` - the inherited constant |
| `peak_hold` | `off` (the line is the level), `1.5s`, `3s`, `6s` | `1.5s` - the inherited hold |

The defaults are the inherited numbers, so a mixer nobody configures meters exactly as before.
`mixerviewoptions::meterFallOff()` feeds both fall-off sites; `applyToStrip` hands each strip's
`Fader` its hold through the new `Fader::setPeakHoldMs`. All of it is GUI-thread work.

Test-first record (`MixerMeteringTest`): before the change the test did not compile (no
`meterFallOff`, no `Fader::peakHoldMs`; build EXIT=2); after it, 12/12 pass (ctest EXIT=0) - the
defaults are the inherited ones, the options are answered, refused by a bad name and saved, the
strip's meter falls by exactly the chosen factor in the peak and the pre-fader modes, and the hold
line holds for each time and follows the level when off.

## 2. MX-005 — show only some channels ("Selected")

The mixer's filters were by type (all, instruments, audio, returns, used). A sixth, **selected**, shows
the master and the channels picked for it:

- `window.mixer_view` takes `selected_channels` (ch-<n> ids) and answers them in mixer order; a channel
  that does not exist is refused `not_found`, the master `invalid_args` (it always shows), and a refused
  call changes nothing;
- the mode bar's **Show** box lists **Selected**, and its **Pick...** button (declaring
  `controlCommand` `window.mixer_view`) opens the channel checklist and switches the filter to it;
- **Ctrl+click** on a strip adds its channel to the set or takes it out (through the same command), and a
  selected strip wears an accent bar along its foot.

The set is kept by each channel's stable id (`MixerChannel::id()`), so it follows a channel when another
is moved or deleted, and `MixerView::clear()` (what `Song::clearProject` calls) forgets it, because a new
project's ids start again.

Test-first record (`MixerMeteringTest`): red - the test did not compile (no
`mixerviewoptions::isSelected`; build EXIT=2); green - 18/18 (ctest EXIT=0). `ControlMixingRouting`
checks the set-and-answer and the master's refusal over the socket.

## 3. MX-134 — live input level meters

`inputmeter::measure` (`src/core/InputMeter.cpp`) already measured the engine's stereo input bus once a
period on the audio thread, but the only reader was `meter.input`, which *takes* the peaks (a one-shot
reading behind the record menu's Input Level), and no GUI read it at all.

- `inputmeter::live()` is a second reader with **its own pair of atomic maxima**, raised by the same
  `measure()` call: it answers the peaks since its own last read and empties only those, so neither
  reader disturbs the other, and a transient between two polls is still read. The audio thread's
  added work is two more relaxed compare-exchange maxima - no allocation, no lock
  (`InputMeterTest::measuringAllocatesNothing`, with a negative control proving the allocation probe is
  live in that binary).
- `InputLevelMeter` (`include/InputLevelMeter.h`) polls it every 40 ms and draws the left and right
  input, -60..0 dB, **with the mixer's ballistics** from section 1 (fall-off and peak hold); a reading at
  full scale latches a clip light that a click clears; its accessible description reads the levels.
- **Large Meters** shows it in a column beside the master's bars.

Test-first record: `InputMeterTest` red - did not compile (no `inputmeter::live`; build EXIT=2), green
6/6 (ctest EXIT=0); `MixerMeteringTest` red - did not compile (no `InputLevelMeter.h`; EXIT=2), green
20/20 (ctest EXIT=0). `ControlMeterCommands` (the `meter.*` socket driver, with the
`audiofileprocessor` module built) and `RtSafetySweep` still pass.

## 4. MX-137 — the stereo phase view (goniometer)

The phase *correlation* was already measured per period in `mixerstrip::updateMeters`
(`src/core/MixerStrip.cpp`) and shown as a number (the strip tooltip, Large Meters, `mixer.strip_get`).
There was no picture of the stereo field short of inserting the Vectorscope plug-in.

**The tap - `PhaseScopeTap` (`include/PhaseScopeTap.h`, `src/core/PhaseScopeTap.cpp`).** A copy of the
tuner's tap (`TunerTap.h`), kept stereo:

- the ring is two fixed `std::array<std::atomic<float>, 4096>` in a static instance - nothing is ever
  allocated for it, on any thread (`static_assert`s that the atomics are lock-free);
- `push(index, frames, count)` is called by `mixerstrip::updateMeters` for every unmuted channel, on the
  mixer's worker threads; for a channel that is not the chosen one it is one relaxed load and a compare;
- the chosen channel's push takes the tuner's seqlock shape (announce `m_reserved`, release fence, write
  the slots, publish `m_head`) and its reset protocol (a reset is a request the producer takes at its
  next push). One addition the tuner does not need: its producer is the one render thread, but mixer
  channels run on several workers at once, so a push that finds another in flight (`m_writing`, one
  `exchange`) drops its block at once rather than wait - possible only in the period the choice changes;
- `latest(left, right, count)` copies the newest frames and refuses a copy the producer lapped.

`PhaseScopeTapTest` holds it: off by default, only the chosen channel is kept, left and right kept
apart, the ring keeps the newest when it wraps, a new channel forgets the old, **zero allocations over
512 pushes (chosen and not) with a negative control proving the allocation probe is live**, and a
reader racing a paced producer for 300 ms never sees a frame whose left and right came from two pushes.

**The view - `PhaseScopeView` / `PhaseScopeWindow` (`include/PhaseScopeView.h`).** A goniometer: each
frame is a point turned 45 degrees (up the mid, across the side), so mono stands up the middle, out of
phase lies flat and one channel alone leans to its diagonal; auto-scaled to the loudest frame. The
window has a channel chooser (followed by stable id), the correlation in figures and as a bar
(-1..+1) under the picture, polls every 40 ms, and points the tap at nothing when it closes.

**Reached from** the Mixer View menu (**Phase Scope...**, beside Large Meters), a channel's **More**
menu (**Phase Scope**), and a new command, **`window.phase_scope`** (`channel`; answers `channel`,
`channel_name`, `correlation` and `frames_seen` - the frames the tap has been fed, the agent's proof the
picture is live). Asking again for the channel it already shows keeps the picture and the count.
`window.phase_scope` is `not_mutating` (a display) in the A16 table; the command surface moves from
809 ids / 76 groups to **810 ids / 76 groups** (snapshot regenerated from a live instance; README's
figure and the A16 histogram block in `docs/RELEASE-NOTES-v0.3.0-alpha.md` re-taken).

Test-first record: `PhaseScopeTapTest` red - did not compile (no `PhaseScopeTap.h`; build EXIT=2),
green 8/8 (ctest EXIT=0); `MixerMeteringTest` red - did not compile (EXIT=2), green 23/23 (ctest EXIT=0),
including the real mixer feeding the tap from its workers (`written() > 0` within 5 s on the Dummy
device). `ControlMixingRouting` drives it over the socket; its first run caught a real defect - every
`window.phase_scope` call re-pointed the tap and so reset its count to 0 (EXIT=8) - fixed by keeping the
tap when the same channel is asked for again (green, EXIT=0).


## One read for a front end's frame: `mixer.meters` (Q050-519)

A front end in another process (the Rune UI) draws every strip's meters and the play head each frame.
Reading them through `mixer.strip_get` is one round trip per strip plus `transport.get_state`: 42 calls
a frame at 41 strips, and past a 60 Hz frame at 161 (Phase 0, S2). `mixer.meters` takes no arguments and
answers all of it at once:

```
{"channels": [{"channel": "ch-1", "rms_left": 0.31, "rms_right": 0.30, "pre_peak_left": 0.52,
               "pre_peak_right": 0.51, "clipped": false, "gain_reduction_db": 0.0}, ...],
 "count": 200,
 "transport": {"playing": true, "paused": false, "position_ticks": 381, "position": 381.42, "tempo": 140}}
```

- `channels` is every mixer channel in mixer order, the master first; the readings are the ones
  `mixer.strip_get` reports under `meters` that change every period (RMS after the fader, the held
  pre-fader peak, the latched clip light, the deepest gain reduction). The VU needle, the per-strip
  loudness and the strip's settings stay in `mixer.strip_get`: they are not per-frame data.
- `transport.position` is the play head between ticks: `position_ticks` plus the fraction of the
  current tick already played. It is always in `[position_ticks, position_ticks + 1)`.
  `transport.get_state` reports the same field.
- It is a read: nothing is cleared (the held peak and the clip light are cleared by `mixer.clear_clips`).

Measured with 200 strips, 600 reads paced at 60 Hz (`tests/control-meters-frame.py`, ctest
`ControlMetersFrame`): round trip p50 1.3 ms, p95 1.7 ms, against 34 ms for 200 `mixer.strip_get`
calls on the same instance. The test holds p95 under 4 ms.

Not built: pushing the frame on the events connection at a requested rate. A front end polls it.
