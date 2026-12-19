FIXED

Cluster new-p11-39: `transport.panic` reported instrument tracks as silenced notes.

## Verdict evidence (REAL, confirmed in this session)

- `src/core/ControlCommandsNoteMoves.cpp:200-208` (pre-fix): `panic()` did
  `instrument->silenceAllNotes(); ++silenced;` once per instrument track and returned
  `{"silenced", silenced}` — the count was tracks visited, with no check whether the
  track had a sounding note.
- `src/core/ControlCommandsNoteMoves.cpp:231-232`: the registration describes the command
  as "Stop every sounding note of every instrument now", so clients read `silenced` as a
  note count.
- `include/InstrumentTrack.h:153` (pre-fix): `void silenceAllNotes(bool removeIPH = false)`
  returned nothing, so the handler had no count of notes actually stopped.
- `src/tracks/InstrumentTrack.cpp:775-796` (pre-fix): `silenceAllNotes()` nulls `m_notes[]`,
  zeroes `m_runningMidiNotes[]`, clears `m_processHandles`, and removes
  NotePlayHandle/PresetPreviewHandle play handles via
  `AudioEngine::removePlayHandlesOfTypes()` — none of that was reported back.
- `src/core/NotePlayHandle.cpp:91-102`: only parent-less handles enter
  `m_processHandles`; chord/arpeggio sub-notes go to the parent's `m_subNotes`. So
  `m_processHandles.size()` is exactly the count of top-level sounding notes.
- `src/core/SessionTuning.cpp:302-305`: the control thread must hold
  `requestChangeInModel()` before walking `m_processHandles`. `silenceAllNotes()` already
  held that guard, so counting there is race-free and adds no new lock/wait.
- `src/core/ControlReversibilityTableDevices.cpp:170`: `transport.panic` is `NotMutating`
  ("it stops sounding notes: playback state, not project state") — unchanged by this fix.
- `src/core/CollabPolicy.cpp:246`: `transport.panic` is on the collab `remoteAllowList()` —
  the corrected count is wire-visible (that is the bug's point); no other wire change.

## The fix (smallest change at the cause)

- `include/InstrumentTrack.h:152-159`: `silenceAllNotes()` now returns `std::size_t`, the
  number of top-level NotePlayHandles removed; added `#include <cstddef>`.
- `src/tracks/InstrumentTrack.cpp:775-809`: inside the existing model-change guard, count
  `m_processHandles.size()` before clearing it and removing the handles, and return it.
  PresetPreviewHandles are removed exactly as before but are not counted (they are not
  notes); a handle still staged in the engine's new-handle list is removed by
  `removePlayHandlesOfTypes()` without entering `m_processHandles` and is not counted
  (documented in the code comment). All other callers (destructor
  `InstrumentTrack.cpp:229`, MIDI CC all-notes-off/all-sound-off
  `InstrumentTrack.cpp:685`, `loadTrackSpecificSettings` `InstrumentTrack.cpp:1276`,
  `PresetPreviewPlayHandle.cpp:128`) ignore the return value, so silencing behaviour is
  unchanged everywhere.
- `src/core/ControlCommandsNoteMoves.cpp:200-216`: `panic()` sums
  `instrument->silenceAllNotes()` over song tracks and reports that. Scope is unchanged
  except for the count: pattern-store tracks were never silenced by `transport.panic`
  and still are not (pinned by the third regression slot).

Realtime/undo/collab notes: no new audio-thread work (the count is one integer read on
the control thread under a lock the function already held); no new command added; the
command stays `NotMutating`; no saved-data impact (the result is never serialized).

## Regression test

`tests/src/core/NoteCommandTransactionsTest.cpp` (existing harness; the three new slots
were added to the existing `NoteCommandTransactionsTest` class because `QTEST_MAIN`
runs exactly one test object — a second class silently never ran, verified in
`test-red1.log`):

- `panicWithNoSoundingNotesReportsZero` — two instrument tracks, no notes → `silenced == 0`.
- `panicCountsSoundingNotesAndSilencesThem` — one held live note → `silenced == 1`,
  `playingNote(key) == nullptr` after, second panic → `0`.
- `panicCountsTwoNotesAndLeavesPatternTrackAlone` — two song notes + one pattern-store
  note → `silenced == 2`, pattern note still sounding.

Determinism: audio processing is stopped in `initTestCase` (existing harness), the
overload shed is disabled via `setOverloadSheddingEnabled(false)` so `processInEvent`
note-ons reliably create handles, and each slot asserts its precondition
(`playingNote(key) != nullptr`) before invoking the command. No sleeps, no wall clock.

## Commands and EXIT codes (logs under logs/)

- RED build: `cmake --build build -j2 --target NoteCommandTransactionsTest` → EXIT=0
  (`build-red3.log`; first attempt `build-red1.log` failed to compile for a missing
  `PatternStore.h` include, fixed, `build-red2.log` EXIT=0).
- RED test: `ctest -R '^NoteCommandTransactionsTest$' --output-on-failure` (from
  `build/tests`) → EXIT=8 (`test-red2.log`): `panicWithNoSoundingNotesReportsZero`
  Actual 2 / Expected 0; `panicCountsSoundingNotesAndSilencesThem` second panic
  Actual 1 / Expected 0 (`NoteCommandTransactionsTest.cpp:286,302`).
- GREEN build (test + `zene`): `cmake --build build -j2 --target NoteCommandTransactionsTest zene` → EXIT=0 (`build-green1.log`).
- GREEN test: `ctest -R '^NoteCommandTransactionsTest$' --output-on-failure` → EXIT=0
  (`test-green1.log`).
- Family: `ctest -R '^(InstrumentTrackRenderPathTest|SessionTuningTest|NotePlaybackTest)$'`
  → EXIT=0 (`test-family1.log`); `ctest -R '^(ArrangingCatchUpTest|RackZoneFeedRunTest)$'`
  → EXIT=8 (`test-family2.log`) — see Other findings.
- Revert proof: `git diff -- <3 product files> > fix.patch && git apply -R fix.patch`
  (APPLY_R_EXIT=0), rebuild EXIT=0 (`build-revert1.log`), `ctest -R '^NoteCommandTransactionsTest$'`
  → EXIT=8 (`test-revert1.log`, same two assertions); `git apply fix.patch`
  (APPLY_EXIT=0), rebuild EXIT=0 (`build-green2.log`), test → EXIT=0 (`test-green2.log`).
- Gates: `python3 .../feature_check.py <worktree>` → EXIT=0 (`gates-1.log`): all 8 PASS.

## Self-check

1. REAL/ALREADY-FIXED/FALSE-POSITIVE? REAL — evidence above (`ControlCommandsNoteMoves.cpp:205`
   pre-fix unconditional `++silenced`); still present on this branch, proven by RED
   (silenced=2 with no notes).
2. Deterministic regression test? Yes — three slots in `NoteCommandTransactionsTest`,
   RED EXIT=8 without the fix, GREEN EXIT=0 with it; revert round-trip proves both.
   No timing/sleeps/races: stopped processing + shed disabled + precondition asserts.
3. Fix at the cause, siblings consistent? Yes — count produced where handles are
   removed (`silenceAllNotes`), previews excluded, sub-notes excluded by construction,
   pattern-store scope deliberately unchanged and pinned; all other callers ignore the
   new return value; `NotMutating` classification and wire field name unchanged.
4. Collateral damage? None found — no serialized data touched; family tests
   (`InstrumentTrackRenderPathTest`, `SessionTuningTest`, `NotePlaybackTest`,
   `RackZoneFeedRunTest`) pass. `ArrangingCatchUpTest` failure is pre-existing
   (see Other findings) and reproduces identically on reverted code.
5. Realtime/undo/commands? Nothing new on the audio thread; no allocation, lock, log or
   wait added (`size()` read under the existing model-change guard); undo untouched
   (command stays non-mutating); no new control command added.
6. Gates? `feature_check.py` EXIT=0, all PASS (`gates-1.log`); registration entries added
   to `tests/upstream-modifications.txt` for the two inherited files changed
   (`include/InstrumentTrack.h`, `src/tracks/InstrumentTrack.cpp`) plus the test file.

### submit_check.py ASK items (submit-check-1.log, RESULT: PASS, no FAIL)

- FAILS reverted / PASSES with fix (exit codes)? Reverted: `git apply -R fix.patch`
  (APPLY_R_EXIT=0) + rebuild EXIT=0 → ctest EXIT=8 (`test-revert1.log`:
  `panicWithNoSoundingNotesReportsZero` Actual 2/Expected 0 at
  `NoteCommandTransactionsTest.cpp:286`; second panic Actual 1/Expected 0 at :302).
  With fix: `git apply fix.patch` (APPLY_EXIT=0) + rebuild EXIT=0 → ctest EXIT=0
  (`test-green2.log`). Initial RED before any product change: EXIT=8
  (`test-red2.log`, same two assertions).
- Deterministic (no wall clock/sleeps/races)? Yes. Seams: audio processing stopped in
  `initTestCase` (`audioDev()->stopProcessing()`, existing harness), overload shed
  disabled via `Engine::audioEngine()->setOverloadSheddingEnabled(false)` so
  `processInEvent` note-ons deterministically create handles, and each slot asserts
  `playingNote(key) != nullptr` before invoking `transport.panic` through
  `ControlRegistry`. No sleeps, no timers, no threads beyond the stopped device.
- Fix at the cause, every caller/sibling checked? Callers of `silenceAllNotes()`:
  destructor (`InstrumentTrack.cpp:229`), MIDI CC all-notes-off/all-sound-off
  (`InstrumentTrack.cpp:685`), `loadTrackSpecificSettings`
  (`InstrumentTrack.cpp:1288`), two further internal sites (`:1502`, `:1526`), and
  `PresetPreviewPlayHandle.cpp:128` — all ignore the new return value; silencing
  behaviour identical. `transport.panic` is the only consumer of the count.
- No collateral damage / limits? No limit added. No serialized/project data, undo, or
  command-registration surface changed; `NotMutating` record and wire field name
  `silenced` unchanged. Family tests pass (see Other findings for the one
  pre-existing, unrelated failure, proven identical on reverted code).
- ALREADY-FIXED/FALSE-POSITIVE evidence? N/A — verdict is FIXED (REAL bug).
- Sibling commands consistency: in the changed file
  `src/core/ControlCommandsNoteMoves.cpp`, `scale.detect` (`detectScale`,
  :167-198) is read-only over clip notes and never calls `silenceAllNotes()` —
  unaffected; `note.move_to_track` / `note.split_by_pitch` edit clip notes, not
  sounding handles — unaffected. The other asked commands live in files this lane did
  not touch and none calls `silenceAllNotes()` or reads `silenced` (verified by
  searching `silenceAllNotes` / `transport.panic` / `silenced` across `src/core`):
  `scale.custom`, `scale.define` (`ControlCommandsNoteHarmony.cpp`),
  `scale.from_detected_key`, `scale.get_state`, `scale.list`, `scale.root_set`,
  `scale.set`, `scale.snap_notes`, `transport.audition_start` /
  `transport.audition_stop` (`ControlCommandsRange.cpp`), `transport.get_state`,
  `transport.groove`, `transport.low_latency`, `transport.metronome_options`
  (`ControlCommandsNotePlayback.cpp`). `transport.panic` itself stays `NotMutating`
  (`ControlReversibilityTableDevices.cpp:170`) and on the collab allowlist
  (`CollabPolicy.cpp:246`) — only its reported count is corrected.

## Other findings

- Pre-existing, unrelated: `ArrangingCatchUpTest::newDocumentsCarryTheirTypesTemplate`
  fails with "'mastering.ok' returned FALSE. (the mastering template could not be written
  to /home/kruzzzzy/.cache/ArrangingCatchUpTest/document-templates/mastering.mpt)"
  (`test-family2.log`). It fails identically with the fix reverted
  (`test-revert-arranging.log`, EXIT=8) — a cache-directory write problem in this
  environment, not this change. Left untouched per scope rules.
