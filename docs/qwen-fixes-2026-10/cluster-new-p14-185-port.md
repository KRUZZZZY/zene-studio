FIXED

Cluster new-p14-185-port: "Port: Resetting strip settings leaves the channel note behind"

Verdict: REAL, fixed.

## Evidence

- `mixerstrip::save()` persists the channel note (`src/core/MixerStrip.cpp:406`:
  `if (!c.m_note.isEmpty()) { e.setAttribute(QStringLiteral("note"), c.m_note); }`) and
  `mixerstrip::load()` restores it (`src/core/MixerStrip.cpp:431`: `c.m_note = e.attribute(QStringLiteral("note"));`).
  The note is therefore a strip setting like every other saved field.
- `mixerstrip::reset()` (`src/core/MixerStrip.cpp:434-454`) returned trim, polarity, mono, swap, input-mono,
  crossfade side, EQ gains/frequency, pan mode, pan right, width, solo safe, meter mode and manual offset
  to their defaults — every persisted field except `m_note`, which `reset()` never touched.
- The only caller of `mixerstrip::reset()` is `Mixer::clearChannel()` (`src/core/Mixer.cpp:2726`), which resets
  name, colour, volume, pan, mute and solo alongside it. A cleared channel (e.g. the master after
  `Mixer::clear()`, `src/core/Mixer.cpp:2702`) therefore kept showing the previous note in its tooltip
  (`src/gui/MixerStripInfo.cpp:264` appends `channel->m_note` to the strip tip).
- The command layer (`ControlCommandsMixerStrip.cpp`) snapshots and reapplies `m_note` through its own
  `StripSettings`/`applySettings` path (lines 171, 188, 204), so `mixer.set_strip` undo was unaffected.

## Fix

One line in `mixerstrip::reset()` (`src/core/MixerStrip.cpp:454`, after `c.m_eqState.fill(0.f);`):

```cpp
c.m_note.clear();  // the channel note (saved/loaded with the strip): a reset channel starts with none
```

`reset()` is control-thread state (called from `Mixer::clearChannel()`); the change allocates nothing on the
audio thread, adds no control command, and does not alter save/load formats — old projects load as before.

## Regression test

`ConsoleStripTest::resettingAStripClearsItsChannelNote` (`tests/src/core/ConsoleStripTest.cpp`), right after
the sibling `resettingAStripClearsItsEqFilterHistory` (new-p14-186): sets `m_note` on channel 3, then
exercises both entry points — pass 0 `mixerstrip::reset(*c)`, pass 1 `Engine::mixer()->clearChannel(3)` —
and asserts the note is empty. (An earlier draft in `MixerStripTest.cpp` was moved here: that file already
exceeds the 500-line gate, and the gate counts any file the change touches as new.)

RED (before fix):
- `./build/tests/ConsoleStripTest resettingAStripClearsItsChannelNote` EXIT=1 — `'c->m_note.isEmpty()' returned FALSE` (logs/test-6-red.log)

GREEN (after fix):
- `ctest -R "ConsoleStripTest|MixerStripTest" --output-on-failure` from build/tests EXIT=0 (logs/test-7-green.log)

## Procedure 4b (test catches the bug)

The product patch was saved with `git diff HEAD~1 HEAD -- src/core/MixerStrip.cpp > .../logs/fix.patch`
(the fix is committed, so a plain `git diff` is empty).

- `git apply -R .../logs/fix.patch` APPLY_REVERSE_EXIT=0; rebuild `ConsoleStripTest` BUILD_EXIT=0 (logs/build-6-red.log)
- `./build/tests/ConsoleStripTest resettingAStripClearsItsChannelNote` EXIT=1 (logs/test-6-red.log)
- `git apply .../logs/fix.patch` APPLY_EXIT=0; rebuild `zene ConsoleStripTest MixerStripTest` BUILD_EXIT=0 (logs/build-7-green.log)
- `ctest -R "ConsoleStripTest|MixerStripTest"` EXIT=0 (logs/test-7-green.log)

## Gates

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` EXIT=0, RESULT: PASS (logs/gates2.log; an earlier run failed only on file-length for the test file, now moved).

## Self-check (answers to submit_check ASK items, with evidence)

1. **Test FAILS without the fix, PASSES with it.** RED: `git apply -R logs/fix.patch` (exit 0), rebuild exit 0
   (logs/build-6-red.log), `./build/tests/ConsoleStripTest resettingAStripClearsItsChannelNote` EXIT=1
   (logs/test-6-red.log). GREEN: `git apply logs/fix.patch` (exit 0), rebuild exit 0 (logs/build-7-green.log),
   `ctest -R "ConsoleStripTest|MixerStripTest"` EXIT=0 (logs/test-7-green.log).
2. **Deterministic.** No timing, sleeps, or threads: the test writes `m_note` directly and calls
   `mixerstrip::reset` / `Mixer::clearChannel` synchronously, then asserts the string is empty
   (`tests/src/core/ConsoleStripTest.cpp`, `resettingAStripClearsItsChannelNote`).
3. **Fix at the cause, complete.** The omission was in `mixerstrip::reset()` itself
   (`src/core/MixerStrip.cpp:434-454`): it is the single "every strip setting back on its default"
   function, and `m_note` is a persisted strip setting (saved at `src/core/MixerStrip.cpp:406`, loaded at
   `:431`). Its only caller is `Mixer::clearChannel()` (`src/core/Mixer.cpp:2726`, grep-verified), checked
   and consistent — it now clears the note too. Siblings checked: `save()`/`load()` unchanged and still
   round-trip the note; the control-command `StripSettings` snapshot (`ControlCommandsMixerStrip.cpp:171,188,204`)
   already carries and reapplies `m_note`, untouched.
4. **No collateral damage.** Save format unchanged: a non-empty note is still saved, an absent one still
   loads as empty (`src/core/MixerStrip.cpp:406,431` untouched), so old projects load exactly as before.
   No limit or check was added. `reset()` runs on the control thread (from `clearChannel`); the added
   `QString::clear()` is on that path only — nothing new on the audio thread, no new control command, no
   undo change (the command layer is untouched).
5. **Not ALREADY-FIXED / FALSE-POSITIVE.** The omission is visible in `reset()` as committed
   (`src/core/MixerStrip.cpp:434-454` before this change): every other persisted field is reset, `m_note`
   is not; the RED run above proves it behaviourally.

- Pre-existing `git status` was clean; only `src/core/MixerStrip.cpp`, `tests/src/core/ConsoleStripTest.cpp`
  and this report are staged/committed.
- The fix covers both reset entry points (direct `mixerstrip::reset` and `Mixer::clearChannel` through it):
  the regression test exercises both passes.
- Sibling paths checked: `save()`/`load()` round-trip the note (unchanged); the control-command
  `StripSettings` snapshot already carries the note (unchanged). No other caller of `reset()` exists
  (grep: `src/core/Mixer.cpp:2726` only).
- No audio-thread code touched; no new control command; undo behaviour unchanged (command layer untouched).
- Old projects: save format unchanged, `m_note` still saved when non-empty and loaded when present.

## Other findings

- None.
