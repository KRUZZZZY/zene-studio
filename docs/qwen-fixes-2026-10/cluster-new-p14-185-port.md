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

`MixerStripTest::resettingAStripClearsItsChannelNote` (`tests/src/core/MixerStripTest.cpp`), inserted after
`clearingAChannelResetsItsStripSettings`: sets `m_note` on channel 3, then exercises both entry points —
pass 0 `mixerstrip::reset(*c)`, pass 1 `Engine::mixer()->clearChannel(3)` — and asserts the note is empty.

RED (before fix):
- `cmake --build build -j4 --target MixerStripTest` EXIT=0 (logs/build-1.log)
- `ctest -R MixerStripTest --output-on-failure` from build/tests EXIT=8 (logs/test-1-red.log)
- Single case: `./build/tests/MixerStripTest resettingAStripClearsItsChannelNote` EXIT=1,
  `FAIL! ... 'c->m_note.isEmpty()' returned FALSE. Loc: [../../tests/src/core/MixerStripTest.cpp(453)]` (logs/test-2-red-single.log)

GREEN (after fix):
- `cmake --build build -j4 --target zene MixerStripTest` EXIT=0 (logs/build-2-green.log)
- `ctest -R MixerStripTest --output-on-failure` from build/tests EXIT=0, 1/1 passed (logs/test-3-green.log)

## Procedure 4b (test catches the bug)

- `git diff -- src/core/MixerStrip.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` EXIT=0
- rebuild `MixerStripTest` EXIT=0 (logs/build-3-revert.log)
- `./build/tests/MixerStripTest resettingAStripClearsItsChannelNote` EXIT=1 (logs/test-4-reverted.log)
- `git apply .../logs/fix.patch` EXIT=0; rebuild EXIT=0 (logs/build-4-restored.log)
- `ctest -R MixerStripTest` EXIT=0 (logs/test-5-green2.log)

## Gates

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` EXIT=0 — see logs/gates.log.

## Self-check

- Pre-existing `git status` was clean; only `src/core/MixerStrip.cpp`, `tests/src/core/MixerStripTest.cpp`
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
