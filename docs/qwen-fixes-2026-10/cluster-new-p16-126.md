FIXED

# cluster new-p16-126: a valid key-range update can briefly drop every note

## Verdict: REAL, fixed

Evidence (before the fix, base 34b5e30a24):
- `src/core/MidiInputTransform.cpp` `fromJson()` stored each named setting with its own relaxed
  store, in `settings()` table order: `key_low` (table row 2) before `key_high` (row 3).
  `reset()` and `load()` stored them one by one in the same order.
- `noteOn()` (`src/core/MidiInputTransform.cpp:97` before the fix) read
  `key < m_keyLow.load(Relaxed) || key > m_keyHigh.load(Relaxed)`: two separate loads on the MIDI
  input thread (`src/tracks/InstrumentTrackNotes.cpp:163`, `m_inputTransform.apply`), while the UI
  thread writes (`src/core/ControlCommandsInputTransform.cpp:62-63`, track.input_transform_set and
  its undo; `src/tracks/InstrumentTrack.cpp:1300`, project load).
- Moving 0..20 to 30..40, a note-on between the two stores saw 30..20 and was dropped (and marked
  `Dropped`, so its note-off was dropped too). The regression test reproduces exactly that
  interleaving (see RED below).

## Fix

- `include/MidiInputTransform.h`: new `std::atomic<int> m_keyRange` = `key_low | key_high << 8`,
  initialised to the identity 0..127.
- `src/core/MidiInputTransform.cpp` `updateActive()`: publishes `m_keyRange` from the two settings in
  one store. `updateActive()` already runs at the end of every writer (`fromJson`, `reset`, `load`)
  after all stores, and every range it can publish has already been validated
  (low <= high is checked in `fromJson`, including for `load`'s candidate; `reset` gives 0..127).
- `noteOn()` reads the range with ONE relaxed load of `m_keyRange`. A single atomic value is never
  torn, so the input thread sees either the whole old range or the whole new one. No race detector
  runs on this box (no local TSan). This argument rests on the design: one writer thread, and one
  atomic word read with one load.
- The settings table (`m_keyLow` / `m_keyHigh`) stays the UI-thread source of truth for `toJson`,
  validation, save and `updateActive`, so saved projects, JSON replies and undo state are unchanged.
- Realtime: `noteOn()` now does one atomic load where it did two. Nothing new allocates, locks or
  logs on the input thread.
- Test seam: `setStoreProbeForTest(probe, context)` plus a private `store()` helper, which the three
  writers use. After each setting is stored, it calls the probe if one is set (null in production,
  UI thread only). This lets the test run `apply()` at the exact point between two stores, with no
  threads or sleeps.
- No control commands were added. Both product files are fork files, already in `tests/fork-sources.txt`.

## Regression tests

`tests/src/core/MidiInputTransformTest.cpp`:
- `aRangeUpdateIsNeverSeenHalfWritten()` (fromJson path) and `aLoadedRangeIsNeverSeenHalfWritten()`
  (load path). Both start from 0..20 and move to 30..40. After each store, the probe sends a note-on
  in the old range (key 10) and one in the new range (key 35), on its own channel. It asserts that at
  least two probe calls happened and that no call dropped both. After the update, 35 passes and 10 is
  dropped, and the release of every key-10 note that went down mid-update passes with key 10.
  Shared helpers: `rangeProbe`, `verifyNoTornRange` (line 102), `verifyRangeSettled`.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-126.r1/logs)

The test seam and the test were staged before the fix, so `git diff` (working tree against the
index) on the product files is exactly the fix.

| # | Command | EXIT |
|---|---|---|
| 01 | `cmake --build build --target MidiInputTransformTest -j4 > logs/01-build-red.log 2>&1` (seam + test, no fix) | 0 |
| 02 | `cd build/tests && ctest -R MidiInputTransformTest --output-on-failure > logs/02-test-red.log 2>&1` | 8 |
| 03 | `cmake --build build --target MidiInputTransformTest -j4 > logs/03-build-green.log 2>&1` (with fix) | 0 |
| 04 | `ctest -R MidiInputTransformTest --output-on-failure > logs/04-test-green.log 2>&1` | 0 |
| 4b | `git diff -- src/core/MidiInputTransform.cpp include/MidiInputTransform.h > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 05 | `cmake --build build --target MidiInputTransformTest -j4 > logs/05-build-unfixed.log 2>&1` | 0 |
| 06 | `ctest -R MidiInputTransformTest --output-on-failure > logs/06-test-unfixed.log 2>&1` | 8 |
| 4b | `git apply logs/fix.patch` | 0 |
| 07 | `cmake --build build --target MidiInputTransformTest -j4 > logs/07-build-refixed.log 2>&1` | 0 |
| 08 | `ctest -R MidiInputTransformTest --output-on-failure > logs/08-test-refixed.log 2>&1` | 0 |
| 09 | `cmake --build build --target zene -j4 > logs/09-build-zene.log 2>&1` (header change) | 0 |
| 12 | `cmake --build build --target MidiInputGateTest InstrumentTrackRenderPathTest MidiInputTransformTest -j4 > logs/12-build-family.log 2>&1` | 0 |
| 13 | `ctest -R "MidiInput\|InstrumentTrack\|InputTransform" --output-on-failure > logs/13-test-family.log 2>&1` (4 tests, 100% passed) | 0 |
| 11 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/11-gates.log 2>&1` | 0 |

RED output (02 and 06 alike), the only failures, `Totals: 19 passed, 2 failed`:
```
FAIL!  : MidiInputTransformTest::aRangeUpdateIsNeverSeenHalfWritten() 'probe.torn == 0' returned FALSE. (mid-update the range was neither the old nor the new one: every note was dropped)
   Loc: [../../tests/src/core/MidiInputTransformTest.cpp(102)]
FAIL!  : MidiInputTransformTest::aLoadedRangeIsNeverSeenHalfWritten() 'probe.torn == 0' returned FALSE. (mid-update the range was neither the old nor the new one: every note was dropped)
   Loc: [../../tests/src/core/MidiInputTransformTest.cpp(102)]
```
(Run 10, `logs/10-test-family.log`, EXIT 8: two of its tests were "Not Run" because their binaries
had not been built yet. Runs 12 and 13 built them and passed.)

Gates (`logs/11-gates.log`): fork-sources, all-sources-reproduce, no-upstream-regression,
check-namespace, no-tautology, doc-figures, complexity, file-length are all PASS. `RESULT: PASS`.

## Self-check

- Fails without the fix and passes with it: with the product change reversed
  (`git apply -R logs/fix.patch`, EXIT 0), ctest gave EXIT 8 (log 06, both new tests fail on
  `probe.torn == 0`). After `git apply logs/fix.patch` (EXIT 0), ctest gave EXIT 0 (log 08). The
  first RED run (log 02, EXIT 8) and GREEN run (log 04, EXIT 0) agree.
- Deterministic: no threads, sleeps or clocks. The seam `MidiInputTransform::setStoreProbeForTest()`
  calls the test's probe synchronously after each setting store, so `apply()` runs at exactly the
  point between the `key_low` and `key_high` stores. The inputs are fixed keys (10 and 35) and
  ranges (0..20 then 30..40).
- At the cause and complete: the input thread's only range read (`noteOn()`) now uses the packed
  value. All three writers (`fromJson`, `reset`, `load`) go through `store()` and end in
  `updateActive()`, which publishes the pair. Callers checked: `src/tracks/InstrumentTrackNotes.cpp:163`
  (apply, input thread), `src/core/ControlCommandsInputTransform.cpp:62-63` (reset+fromJson, UI
  thread), `src/tracks/InstrumentTrack.cpp:1189/1300` (save/load). `toJson`/`save` still read the
  table fields, which hold the same values. The 4-test MIDI/instrument family passed (log 13, EXIT 0).
- No collateral damage: the saved attribute and the JSON shape are unchanged (`save()`/`toJson()`
  are untouched and still read `m_keyLow`/`m_keyHigh`). No new limit or check was added. Validation
  is unchanged. `m_keyRange` starts at the identity 0..127, the same as the table defaults. Gates
  PASS (log 11).
- ALREADY-FIXED / FALSE-POSITIVE: not applicable. The verdict is FIXED, and RED (logs 02 and 06) shows
  the bug on the unfixed code.

Delegation: Sonnet wrote the two regression tests and ran the RED build and test (logs 01-02).
Haiku ran GREEN, the 4b reverse/apply proof, the zene rebuild and the gates (logs 03-11). DeepSeek
built and ran the remaining family tests, but its sandbox could not write the log folder, so I reran
that step myself (logs 12-13). I diagnosed the bug, designed the fix and wrote the seam and the fix.

## Other findings

- `src/core/ControlCommandsInputTransform.cpp:62-63` (undo/redo `restore()`) calls `reset()` and
  then `fromJson()` with the whole state. Between the two, the input thread briefly sees the
  identity transform: every key passes, with no transpose or velocity change. The range is never
  inverted, so this is not this bug. The `reset()` looks redundant, because the state names every
  setting. Not changed here.
- The other settings (transpose, scale mask, velocity) are still published one by one, so one note
  can see a mix of old and new values across settings. That is a different, milder issue than
  dropping notes, and not changed here.
