FIXED

# Cluster new-p14-125: clearing an input transform by loading state left the old transform active

## The finding

`MidiInputTransform` is saved only when set, and its `load()` leaves the
current transform unchanged when the `inputtransform` attribute is absent.
That is correct for an instrument *preset* (which never carries the
attribute), but a full-state load - a project checkpoint restored into a
live track by the journal - uses the same `load()`. Restoring a snapshot
saved while the transform was the identity (which writes no attribute)
therefore failed to clear a transform set since the snapshot.

## Verdict and evidence

**REAL, fixed.** Verified in this worktree before editing:

- `src/core/MidiInputTransform.cpp:222-228` - `save()` writes nothing for
  the identity: `if (!active()) { return; }`. A cleared/never-set
  transform is indistinguishable in XML from an old file.
- `src/core/MidiInputTransform.cpp:230-235` - `load()` early-returns on an
  empty attribute, with the comment at `:232-233` giving the preset
  rationale: an instrument preset "must not reset what the user set on
  the track".
- `src/tracks/InstrumentTrack.cpp:1191` (pre-fix) - save honours the
  preset/full-state split: `if (!presetMode) { m_inputTransform.save(thisElement); }`
  (a preset never carries the attribute).
- `src/tracks/InstrumentTrack.cpp:1302` (pre-fix) - load ignored that
  split: `m_inputTransform.load(thisElement); // (absent: left as it is)`
  inside `loadTrackSpecificSettings(thisElement, bool presetMode)`, whose
  `presetMode` was never consulted for the transform. This is the only
  product call site of `m_inputTransform.load()` (multi-grep over
  `inputTransform.load` / `m_inputTransform.load` returns only this line).
- `src/core/Track.cpp:901-915` - preset loads call
  `loadTrackSpecificSettings(node, true)` and return early;
  `src/core/Track.cpp:980-983` - full-state loads call it with `false`;
  `src/core/Track.cpp:1084-1087` `loadPreset` -> `loadTrack(element, true)`;
  `src/core/Track.cpp:1101-1105` `loadSettings` -> `loadTrack(element, false)`.
- `src/core/ProjectJournal.cpp:82` - checkpoint undo/redo restores into
  the LIVE track via `jo->restoreState(...)`, reaching
  `SerializingObject::loadSettings` (`src/core/SerializingObject.cpp:69-71`)
  and hence the full-state branch above.
- `src/core/Track.cpp:73-85` - the codebase's own restore schema states
  the rule this violated: "a journal checkpoint restores by RE-LOADING
  the element, so state that survived its own absence could never be
  taken back off".
- `src/tracks/InstrumentTrackNotes.cpp:154-163` - the consumer:
  `handleInputTransform` applies `m_inputTransform` whenever `active()`
  on external MIDI, which is why a stale transform kept transposing live
  input after restore.

Siblings checked for consistency:

- `src/core/ControlCommandsInputTransform.cpp:57-64` - the transform
  command's own undo `restore()` already does `reset()` + `fromJson(state)`,
  so `track.input_transform_set` undo/redo was unaffected; only
  whole-track checkpoint restores hit the bug. No change needed there.
- `src/core/ArticulationMap.cpp:115-118` - the parallel `articulations`
  attribute already resets on absence (`if (raw.isEmpty()) { m_entries.clear(); return; }`).
  Not mirrored blindly: the transform's save is preset-gated
  (`InstrumentTrack.cpp:1191`) whereas articulations are saved
  unconditionally (`:1192`), so the transform needs the `presetMode`
  distinction and articulations do not.
- `src/tracks/InstrumentTrack.cpp:1315-1316` (post-fix numbering) -
  neighbours `delayms`/`offsetframes` reset on absence via
  `attribute(..., "0")`; both are also saved into presets, so they never
  needed the distinction.

## The fix

At the single call site, `src/tracks/InstrumentTrack.cpp:1302-1313`
(post-fix): when `!presetMode` and the element has no `inputtransform`
attribute, `m_inputTransform.reset()`; otherwise `m_inputTransform.load(thisElement)`
as before. `MidiInputTransform::load()`/`save()` and the header are
unchanged, so direct `load()` callers (existing tests) keep their
semantics.

Key properties:

- **Present-but-malformed still preserves.** The reset is gated on
  `hasAttribute`, not on empty/invalid text, so an attribute that is
  present but unparseable/non-object/invalid still goes through
  `load()`'s candidate-first path
  (`MidiInputTransform.cpp:241-250`), which keeps the in-force transform.
  Pinned by the existing `aMalformedSavedTransformKeepsTheOneInForce`
  and `aValidJsonArrayIsNotATransform` tests, which still pass.
- **Preset loads still preserve.** With `presetMode == true` the code
  takes the `load()` branch, whose empty-attribute early return leaves
  the track's transform alone - the contract stated at
  `MidiInputTransform.cpp:232-233`.
- **Old projects unchanged.** Pre-feature files have no attribute and
  fresh tracks start at the identity, so clearing is a no-op there; only
  live-track reloads (journal checkpoints) change, which is the intended
  reset-on-absence rule of `TRACK_RESTORE_SCHEMA`
  (`src/core/Track.cpp:73-85`).
- **Realtime.** `reset()` is relaxed atomic stores of the identity
  values (`MidiInputTransform.cpp:209-213`); the load path already runs
  under `lock()` after `silenceAllNotes`
  (`InstrumentTrack.cpp:1276-1278` pre-fix numbering). No allocation,
  lock or logging is added, and `reset()` deliberately does not clear
  the held-note table, matching the existing command-undo path
  (`ControlCommandsInputTransform.cpp:62`), so note-off `follow()`
  semantics (`MidiInputTransform.cpp:112-127`) are untouched. No new
  control command was added, so no undo step or snapshot canary moves.
  (Local TSan is unavailable on this box per the job brief; the race
  argument is the design above - relaxed atomics read on the MIDI input
  thread, written under the track lock on the load thread, exactly as
  the pre-existing `load()` writes them.)

## Regression test

`tests/src/core/MidiInputTransformTest.cpp`,
`aFullStateLoadWithoutTheAttributeClearsTheTransform()` (added to the
already-registered test target; `tests/CMakeLists.txt:1080`, no new
file/target). Deterministic, synchronous XML only - no sleeps, clocks
or timing:

1. Create an `InstrumentTrack`; save its state while the transform is
   the identity and assert the saved `<instrumenttrack>` element has no
   `inputtransform` attribute.
2. Set transpose -12 via `track.input_transform_set`; assert active.
3. Negative control: `loadTrackSpecificSettings(identitySettings, true)`
   (preset mode) must leave the transform active at -12.
4. `restoreState(identityState)` (the journal checkpoint path into the
   live track) must clear it: `!active()` and transpose 0.

Test matrix covered together with the existing suite: identity
(`theIdentityChangesNothing`), valid attribute replaces in-force
(`aMalformedSavedTransformKeepsTheOneInForce`, second half),
present-but-malformed/non-object preserves (same test plus
`aValidJsonArrayIsNotATransform`), absent+preset preserves and
absent+full clears (new test), command undo/redo
(`theCommandsUndoAndTheFile`).

## Commands and exit codes (all observed this session)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-125.r1/logs`.
`ctest` commands were run from `build/tests`; build commands from the
worktree root. Every build/test command was redirected to its log file
(not piped) and its `EXIT=` was printed by the shell.

| # | Command | Log | EXIT / result |
|---|---|---|---|
| 1 | `cmake --build build --target MidiInputTransformTest -j4 > .../build-1-red.log 2>&1` | `build-1-red.log` | 0 |
| 2 | `ctest -R '^MidiInputTransformTest$' --output-on-failure > .../test-1-red.log 2>&1` (test added, no fix) | `test-1-red.log` | **8** - FAIL `aFullStateLoadWithoutTheAttributeClearsTheTransform()` at `MidiInputTransformTest.cpp(384)`: `'!track->inputTransform().active()' returned FALSE (a full-state load without inputtransform left the old transform active)`; 19 passed, 1 failed. The preset negative control (asserts just before) passed. |
| 3 | `cmake --build build --target zene MidiInputTransformTest -j4 > .../build-2-green.log 2>&1` | `build-2-green.log` | 0 |
| 4 | `ctest -R '^MidiInputTransformTest$' --output-on-failure > .../test-2-green.log 2>&1` | `test-2-green.log` | 0 - 1/1 passed |
| 5 | `git diff -- src/tracks/InstrumentTrack.cpp > .../logs/fix.patch` | `fix.patch` | DIFF_EXIT=0 |
| 6 | `git apply -R .../logs/fix.patch` | - | APPLY_REVERSE_EXIT=0 (only the test file remained modified) |
| 7 | `cmake --build build --target MidiInputTransformTest -j4 > .../build-3-reverse.log 2>&1` | `build-3-reverse.log` | 0 |
| 8 | `ctest -R '^MidiInputTransformTest$' --output-on-failure > .../test-3-reverse-red.log 2>&1` (fix reversed) | `test-3-reverse-red.log` | **8** - same single FAIL at `MidiInputTransformTest.cpp(384)`; 19 passed, 1 failed |
| 9 | `git apply .../logs/fix.patch` | - | APPLY_EXIT=0 |
| 10 | `cmake --build build --target zene MidiInputTransformTest -j4 > .../build-4-green2.log 2>&1` | `build-4-green2.log` | 0 |
| 11 | `ctest -R '^MidiInputTransformTest$' -V > .../test-4-green2.log 2>&1` | `test-4-green2.log` | 0 - `PASS : MidiInputTransformTest::aFullStateLoadWithoutTheAttributeClearsTheTransform()`; Totals: 20 passed, 0 failed, 0 skipped |
| 12 | `cmake --build build --target InstrumentLayerZonePublishTest ModulationAudioViewTest ArticulationPlaybackTest -j4 > .../build-5-collateral.log 2>&1` then `ctest -R '^(InstrumentLayerZonePublishTest\|ModulationAudioViewTest\|ArticulationPlaybackTest)$' --output-on-failure > .../test-5-collateral.log 2>&1` | `test-5-collateral.log` | 8 - `InstrumentLayerZonePublishTest` failed only on `'!m_device.isEmpty()' (no loadable instrument: build the instrument plugins (e.g. the audiofileprocessor target))` in 2 slots; the other two suites passed. Unrelated missing-plugin prerequisite, not this change. |
| 13 | `cmake --build build --target audiofileprocessor -j4 > .../build-6-audiofileprocessor.log 2>&1` then rerun of step 12's ctest to `test-6-collateral2.log` | `test-6-collateral2.log` | build 0; ctest 0 - 3/3 passed |
| 14 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../feature-check-1.log 2>&1` | `feature-check-1.log` | 0 - all 8 rows PASS, `RESULT: PASS` (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity "no new item in your files", file-length "no new item in your files") |

Steps 5-11 are the reverse proof (procedure 4b): the test fails with
the product change reversed (EXIT 8) and passes with it re-applied
(EXIT 0).

## Self-check

- **Verdict REAL with evidence.** Root cause cited above from files
  read this session: `MidiInputTransform.cpp:222-235,241-250`,
  `InstrumentTrack.cpp:1191` (save split) vs pre-fix `:1302` (load
  ignoring it), `Track.cpp:73-85,901-915,980-983,1084-1105`,
  `ProjectJournal.cpp:82`, `SerializingObject.cpp:69-71`,
  consumer `InstrumentTrackNotes.cpp:154-163`.
- **Regression test fails without / passes with the fix.** Steps 1-2
  (RED, EXIT 8, FAIL at the full-state assertion) and steps 5-11
  (reverse proof: `git apply -R` -> EXIT 8; `git apply` -> EXIT 0,
  20 passed / 0 failed / 0 skipped). No skip was added anywhere; the
  new slot contains no `QSKIP`/`QEXPECT_FAIL`.
- **Deterministic.** Synchronous `saveState`/`restoreState` XML round
  trip only; no wall-clock, sleeps, threads or races. The preset
  negative control is in the same slot, before the full-state restore.
- **Fix at the cause, complete.** The single product call site of
  `m_inputTransform.load()` is gated on `!presetMode && !hasAttribute(...)`;
  verified by multi-grep (only one match). The command-undo sibling
  (`ControlCommandsInputTransform.cpp:62-63`) already resets and is
  untouched; the articulation sibling already resets on absence for its
  own (different) save contract and is untouched; neighbours
  `delayms`/`offsetframes` already reset on absence.
- **No collateral damage.** No format change: `save()` is untouched, so
  old projects and presets load exactly as before (fresh tracks start
  at the identity, making the new reset a no-op there). Present-but-
  malformed attributes still preserve the in-force transform (existing
  tests pass). Neighbouring load-path suites pass 3/3 once their
  instrument-plugin prerequisite is built (steps 12-13).
- **Realtime / undo / commands.** `reset()` is allocation-free relaxed
  atomic stores, called on the existing locked load path; nothing locks,
  allocates, logs or waits on the audio/MIDI thread. No control command
  added or changed, so undo stays one honest step and the
  ControlCommandsSnapshot canary does not move.
- **Registration / gates.** No new file: the test extends the existing
  `MidiInputTransformTest.cpp` (already in `tests/CMakeLists.txt:1080`
  and `tests/fork-sources.txt`), so no registration-list edit was
  needed; `feature_check.py` EXIT 0 with all rows PASS (step 14),
  including complexity and file-length ("no new item in your files" -
  the new test function is linear, CCN 1).
- **Header rebuild scope.** No header changed, so no wider rebuild was
  triggered; `zene` and the test target were rebuilt with the fix
  (steps 3, 10).
- **ALREADY-FIXED / FALSE-POSITIVE evidence item.** Not applicable: the
  verdict is FIXED (the bug was REAL - see the evidence list above and
  the RED runs in steps 2 and 8, which fail on the unpatched code).
- **Completion check.** `submit_check.py <worktree> new-p14-125` exited
  0 with `RESULT: PASS - submit` (commits on the branch, working tree
  clean, report present, tests added/changed, gates PASS); its five ASK
  items are the five bullets above, each answered with the evidence
  cited there. The log is `submit-1.log` in the log folder (a rerun
  after this Self-check note was added is `submit-2.log`, same result).

## Other findings

None. (The step-12 `InstrumentLayerZonePublishTest` failure was a
missing `audiofileprocessor` plugin build in this tree, resolved in
step 13; it is an environment prerequisite, not a product defect.)
