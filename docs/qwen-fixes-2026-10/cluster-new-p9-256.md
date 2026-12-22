FIXED

Cluster new-p9-256 — "Pending LB302 notes may outlive their raw queued pointers"
(plugins/Lb302/Lb302.cpp, historical line 534).

## Verdict: REAL (now FIXED)

The pending-note ring in `Lb302Synth` stored raw `NotePlayHandle*` values and
`playImpl()` dereferenced them when draining the ring, while nothing removed a
queued handle whose note died before the drain. Worse, the handle destructor
never even notified this instrument in that window: `NotePlayHandle`
only calls `deleteNotePluginData()` when `m_pluginData != nullptr`
(src/core/NotePlayHandle.cpp:159-162), and LB302 set `m_pluginData` only in
`processNote()` on consumption — so a still-queued note was invisible to
`deleteNotePluginData()`, which cleared only `m_playingNote`. Handles are
pooled (`NotePlayHandleManager::release` runs the destructor and returns the
slot for reuse, src/core/NotePlayHandle.cpp:838-844), so draining a stale
entry plays a dead note or, after pool reuse, a different note through this
synth.

Evidence the bug fired (pre-fix test run, log `test-red-2.log`):
`FAIL! Lb302NotePathTest::lb302PendingNoteDestroyedBeforeConsumptionIsNotPlayed()
... (a note destroyed while queued was played: marked=0 playing=1
freqAdopted=1 voiceStarted=1)` — the destroyed handle was adopted as the
playing note, its frequency taken, and its voice started.

## Fix (plugins/Lb302/Lb302.cpp, plugins/Lb302/Lb302.h)

1. Enqueue marking (`Lb302.cpp:584-596`): when `playNoteImpl()` successfully
   claims a ring slot, a never-queued handle (`m_pluginData == nullptr`) is
   marked with a file-local pending sentinel (`s_queuedNoteMarker`,
   `Lb302.cpp:75`). The handle's destructor therefore calls
   `deleteNotePluginData()` even while the note is only queued. Only the
   null state is marked, so a started note keeps `m_pluginData == this` and
   a note queued twice before consumption stays pending until `processNote()`
   promotes it on first use (`Lb302.cpp:621-627`) — first-consumption voice
   start semantics are unchanged.
2. Cancellation on destruction (`Lb302.cpp:682-700`):
   `deleteNotePluginData()` now also bounded-scans the fixed 128-slot ring
   and stores `nullptr` into every slot holding the dying handle (in
   addition to the existing `m_playingNote` clear). Atomic stores only: no
   allocation, lock or log, so it stays realtime-safe on the
   handle-destruction paths the engine already uses.
3. Consumer skips cancelled slots (`Lb302.cpp:660-675`): `playImpl()` loads
   each slot atomically and skips nulls, while still advancing
   `m_notesReadSeq` past them. Ring slots became
   `std::array<std::atomic<NotePlayHandle*>, ...>` (`Lb302.h:299`,
   comment at `Lb302.h:287-293`) so the producer store, consumer load and
   deleter cancellation are all atomic accesses to the same slots; the
   existing ready-sequence release/acquire pairing is unchanged.

Race reasoning (no TSan on this box, per brief): enqueue (claim + mark +
store + publish) runs inside `NotePlayHandle::play()`, which holds the
handle lock (`src/core/NotePlayHandle.cpp:279,374,434`); the destructor
takes the same lock before calling `deleteNotePluginData()`
(`src/core/NotePlayHandle.cpp:147,159-162`), so marking/cancellation for one
handle cannot interleave, and a claimed-but-unpublished slot cannot be
cancelled-then-published stale. Consumer-vs-deleter serialization is the
engine's existing contract for this path: render-stage disposal happens in
`renderStageNoteSetup` before the instruments stage
(src/core/AudioEngine.cpp:1028-1047,1113-1119), and control-thread removal
goes through `requestChangeInModel()` (src/core/AudioEngine.cpp:1992-2014),
the same contract the pre-existing plain `m_playingNote` clear in
`deleteNotePluginData()` already relied on. Slot accesses are atomic
regardless; only the loaded-pointer-to-deref window relies on that contract,
exactly as the old `m_playingNote` dereference in `process()` did.

Siblings checked: `grep m_notesReadySeq` shows LB302 is the only instrument
with this ring queue; other instruments set `m_pluginData` synchronously in
their per-note callback (no deferred consumption window). The consumed-note
path (`m_playingNote` cleared on destruction) and the queue-full failsafe
(dropped notes are never marked — marking happens only after a successful
claim) are unchanged and covered by the pre-existing tests. No settings,
save/load, undo or control-command surface changed.

## Regression tests (tests/src/plugins/Lb302NotePathTest.cpp)

Deterministic, no sleeps/timing; engine disposal is reproduced exactly via
`NotePlayHandleManager::acquire/release`, and the track owns the synth via
`setInstrumentForTest()` so destructor forwarding
(InstrumentTrack.cpp:860-866) is the real engine path.

- `lb302PendingNoteDestroyedBeforeConsumptionIsNotPlayed`: enqueue a pooled
  handle, release it (destructor + pool return) before any `playImpl()`,
  then render one period. Asserts the handle was marked while pending and
  was NOT adopted (no playing note, no frequency, no voice increment).
- `lb302QueuedLiveNoteStartsWhenConsumed`: a live queued note starts on
  consumption (playing note, started marker, frequency and non-zero voice
  increment), stays across a second period, and is cleared from
  `m_playingNote` on destruction.

## Commands and EXIT codes (all output in the run log folder)

- RED (test only, pre-fix): `cmake --build build --target Lb302NotePathTest -j4`
  → EXIT=0 (`build-2.log`); `ctest -R Lb302NotePathTest --output-on-failure`
  from `build/tests` → EXIT=8 (`test-red-2.log`, both new tests FAIL as quoted
  above; all 8 pre-existing tests PASS).
- GREEN: `cmake --build build --target Lb302NotePathTest Lb302FilterMailboxTest zene -j4`
  → EXIT=0 (`build-3.log`); `ctest -R Lb302 --output-on-failure` from
  `build/tests` → EXIT=0 (`test-green-1.log`, 2/2 suites pass).
- 4b proof: `git diff -- plugins/Lb302/Lb302.cpp plugins/Lb302/Lb302.h > .../logs/fix.patch && git apply -R .../logs/fix.patch`
  → EXIT=0; rebuild `Lb302NotePathTest` → EXIT=0 (`build-4-reverted.log`);
  `ctest -R Lb302NotePathTest --output-on-failure` → EXIT=8
  (`test-4b-red.log`, same two FAILs). Then `git apply .../logs/fix.patch`
  → EXIT=0; rebuild `Lb302NotePathTest Lb302FilterMailboxTest zene` → EXIT=0
  (`build-5-reapplied.log`); `ctest -R Lb302 --output-on-failure` → EXIT=0
  (`test-4b-green.log`).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
  → EXIT=0 (`feature-check-1.log`): fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures,
  complexity and file-length all PASS ("no new item in your files").

## Self-check

Answers to the `submit_check.py` ASK items (first run: EXIT=1 in
`submit-check-1.log`, failing only on not-yet-committed state plus these
questions; gates PASS):

- ? "The regression test FAILS with your product change reverted and PASSES
  with it (exit codes)." — Yes, proven twice. Initial RED: build EXIT=0
  (`build-2.log`), `ctest -R Lb302NotePathTest` EXIT=8 (`test-red-2.log`):
  `lb302PendingNoteDestroyedBeforeConsumptionIsNotPlayed` FAILs with
  `marked=0 playing=1 freqAdopted=1 voiceStarted=1` and
  `lb302QueuedLiveNoteStartsWhenConsumed` FAILs with `pending=0`.
  4b reversion proof: product-only patch reverted (`git apply -R`, EXIT=0),
  rebuilt (EXIT=0, `build-4-reverted.log`), test EXIT=8 (`test-4b-red.log`,
  identical two FAILs, all 8 pre-existing tests PASS); patch reapplied
  (EXIT=0), rebuilt `Lb302NotePathTest Lb302FilterMailboxTest zene` EXIT=0
  (`build-5-reapplied.log`), `ctest -R Lb302` EXIT=0 (`test-4b-green.log`,
  2/2 suites PASS).
- ? "The test is deterministic: no wall-clock timing, sleeps or races (name
  the seam or injected values it uses)." — No sleeps, timers or threads.
  Seams: handles come from `NotePlayHandleManager::acquire/release` (the
  exact engine disposal the bug needs, src/core/NotePlayHandle.cpp:838-844),
  the synth is installed with the `setInstrumentForTest()` seam
  (include/InstrumentTrack.h:168-173) so destructor forwarding is the real
  engine path, and enqueue/drain are direct synchronous `playNote()` /
  `play()` calls on the test thread with a fixed `framesPerPeriod()` buffer.
  The "destroyed while queued" state is constructed by ordering those calls,
  not by racing them.
- ? "The fix is at the cause and complete: every caller and sibling of what
  you changed was checked and stays consistent." — Cause had two halves and
  both are fixed: (a) no notification for pending notes, because the
  destructor gates on `m_pluginData` (NotePlayHandle.cpp:159-162) which was
  only set on consumption — enqueue now marks the pending state
  (Lb302.cpp:593), with promotion on first consumption unchanged
  (Lb302.cpp:621-627); (b) no removal of pending entries — the destructor
  path now cancels them (Lb302.cpp:682-699) and the consumer skips
  cancelled slots while advancing its read sequence (Lb302.cpp:660-675).
  Callers/siblings checked: `playNoteImpl` is the ring's only producer and
  `playImpl` its only consumer; `m_notesReadySeq` matches no other
  instrument, so no sibling queue has this pattern (other instruments set
  `m_pluginData` synchronously in their note callback).
  `InstrumentTrack::deleteNotePluginData` forwarding (InstrumentTrack.cpp:
  860-866) and the engine stop/teardown disposal order
  (AudioEngine.cpp:1028-1047, 1113-1119, 1992-2014) were verified as the
  existing serialization contract; queue-full dropped notes stay unmarked
  (marking is after a successful claim) and the pre-existing exhaustion
  tests still PASS. Realtime: the added work is one branch at enqueue, one
  null check per drained slot, and a bounded 128-slot atomic scan on
  destruction — no allocation, lock or log added anywhere.
- ? "No collateral damage: old projects and saved data still load as
  before, and any limit or check you added does not hit other callers that
  legitimately exceed it." — No serialized state, settings, model or
  control-command surface was touched (diff is confined to the note queue
  paths listed above; `saveSettings`/`loadSettings` unchanged), so project
  files load and save exactly as before. No new limit or rejection was
  added: the scan is bounded by the pre-existing ring size
  (`s_maxPendingNotes`, Lb302.h), cancelled entries are only those whose
  handle is being destroyed, and live-note start/stay/clear behaviour is
  asserted unchanged by `lb302QueuedLiveNoteStartsWhenConsumed` plus all
  pre-existing Lb302NotePathTest cases (filter adoption, retry exhaustion)
  PASSing in the green run.
- ? "If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code
  (file:line) or the intended contract that shows it." — Not applicable:
  verdict is REAL/FIXED. It was neither already fixed (pre-fix RED run
  quoted above shows the stale queued handle being played) nor a false
  positive (the destructor notification gap at NotePlayHandle.cpp:159-162
  versus consumption-time marking in the old `processNote()` is the
  mechanism, reproduced deterministically by the new tests).

## Other findings

None.
