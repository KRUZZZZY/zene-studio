FIXED

# cluster new-p9-268: Loudness snapshots can mix reset and pre-reset values

## Verdict evidence (REAL)

Pre-fix code, this branch (`src/core/MasterLoudnessTap.cpp`):

- `clearMeasurement()` stored every published field separately
  (`m_blocksFed`/`m_framesFed` to 0, then each loudness atomic to
  `LufsMeter::MinusInfinity`, then `m_samplePeak` to 0).
- `snapshot()` loaded the same fields one by one with no ordering token.
- The only two callers of `clearMeasurement()` are `setEnabled(true)` (re-arm,
  `MasterLoudnessTap.cpp:95`) and `reset()` (`MasterLoudnessTap.cpp:113`); both
  run on the control thread while a poll on another thread can be inside
  `snapshot()`. A poll that read the counters before the clear and the loudness
  after it returned reset counters beside the old measurement (or the mirror
  image), which breaks the meaning of both halves: `blocks_fed` is how a caller
  tells "nothing sounded yet" from "tap not running" (see
  `src/core/ControlCommandsMeter.cpp:159-161`).

Reproduced deterministically before the fix (see Commands): a snapshot whose
counter reads landed before a reset and whose loudness reads landed after it
returned `blocks=188 integrated=-inf` — old counter, new sentinel — in
`test-2-red.log`. No timing was involved: the new test seam
(`setMasterLoudnessTapSnapshotHookForTesting`, `include/MasterLoudnessTap.h`)
runs the whole reset (or feed) between the two halves of one `snapshot()` call.

## Fix

A seqlock sequence counter over the published fields, the same idiom
`plugins/Eq/EqSpectrumView` already uses (`m_publishSequence` there):

- `include/MasterLoudnessTap.h:245-250` — `std::atomic<std::uint64_t>
  m_publishSequence{0}`; even = no batch in flight, odd = a batch is between its
  first and last store. The class READERS paragraph now states the contract.
- `src/core/MasterLoudnessTap.cpp:126,140` — `clearMeasurement()` brackets all
  its stores with two seq_cst increments. This covers both callers above
  (reset and re-arm) with no per-caller change.
- `src/core/MasterLoudnessTap.cpp:190,194` — `feed()` brackets counters +
  `publish()` the same way, so the sibling writer (a publish landing mid-read)
  is covered too. Two lock-free increments per enabled period: no allocation,
  lock, wait or log added to the audio thread (rule 5).
- `src/core/MasterLoudnessTap.cpp:259-299` — `snapshot()` loads the sequence,
  yields/retries while it is odd, reads the fields under seq_cst fences, and
  retries if the sequence changed across the read. `snapshot()` is only called
  from control/GUI threads (`ControlCommandsMeter.cpp:122`,
  `ControlCommandsMeterSpeech.cpp:72`, tests), never the audio thread.
- The two batch writers cannot overlap by the existing quiesce protocol (a
  publish is inside `m_inFlight`; a clear waits for `m_inFlight == 0` first),
  so sequence parity is never corrupted by racing writers. The one field left
  outside the batches is `m_samplePeak` (updated by a disarmed feed before the
  enabled check and consumed by `takeSamplePeak()`); it can be one period
  fresher than the rest, which the header now says. It is a single atomic and
  was already outside any grouping.
- Test seam (permanent test infrastructure, the feed-hook precedent in the same
  header): `MasterLoudnessSnapshotHook` /
  `setMasterLoudnessTapSnapshotHookForTesting`
  (`include/MasterLoudnessTap.h`, `src/core/MasterLoudnessTap.cpp`), installed
  only under `LMMS_TESTING` and null in production.

No new control commands, no saved-data or project-format change, no change to
any value's meaning: an uncontended snapshot returns exactly what it returned
before.

## Regression tests

`tests/src/core/MeterTapTest.cpp` (existing file for this area):

- `aSnapshotStraddlingAResetIsWhollyOldOrWhollyNew` — arms the tap, feeds 2 s,
  arms the seam so `reset()` runs between the counter and loudness halves of
  one `snapshot()`; asserts the result equals the pre-reset snapshot or the
  post-reset snapshot field-for-field (and that those two really differ).
- `aSnapshotStraddlingAPublishIsWhollyOldOrWhollyNew` — same interleaving with
  a full-scale 100 ms burst published by the seam mid-snapshot; asserts
  wholly-old or wholly-new. (A steady-tone burst was tried first and proved
  vacuous — readings coincided — so the burst changes level; both tests were
  seen failing without the fix below.)

Both are single-threaded and deterministic: the interleaving is produced by
the seam on the reading thread itself. No sleeps, no wall clock, no racing
threads. CCN and file-length gates pass (see gates below).

## Commands and EXIT codes (all output in the run logs folder)

RED (seam + tests, no fix):

- `cmake --build build --target MeterTapTest -j4 > logs/build-2-red.log 2>&1; echo EXIT=$?` → EXIT=0
- `ctest -R '^MeterTapTest$' --output-on-failure > logs/test-2-red.log 2>&1; echo EXIT=$?` (from `build/tests`) → EXIT=8
  - `FAIL! ...aSnapshotStraddlingAReset... (mixed snapshot: blocks=188 integrated=-inf)`
  - `FAIL! ...aSnapshotStraddlingAPublish... (mixed snapshot: blocks=188 frames=96000 integrated=-17.2454)`

GREEN (fix added):

- `cmake --build build --target MeterTapTest zene -j4 > logs/build-3-green.log 2>&1; echo EXIT=$?` → EXIT=0
- `ctest -R '^MeterTapTest$' --output-on-failure > logs/test-3-green.log 2>&1; echo EXIT=$?` → EXIT=0
- `./MeterTapTest aSnapshotStraddlingAResetIsWhollyOldOrWhollyNew aSnapshotStraddlingAPublishIsWhollyOldOrWhollyNew > logs/test-4-green-targeted.log 2>&1; echo EXIT=$?` → EXIT=0

Negative control (procedure 4b): the seqlock logic was isolated as
`logs/fix.patch` (diff from the seam-only state to the fixed state; the seam
itself is test infrastructure kept in both states, the same arrangement the
`cluster-testfix-MixerMeteringTest` report used):

- `git diff -- include/MasterLoudnessTap.h src/core/MasterLoudnessTap.cpp > logs/fix.patch; echo EXIT=$?` → EXIT=0 (141 lines)
- `git apply -R logs/fix.patch; echo EXIT=$?` → EXIT=0
- rebuild (`logs/build-4-negative.log`) EXIT=0; `ctest -R '^MeterTapTest$' ... > logs/test-5-negative.log` → EXIT=8 (both new tests FAIL with the same mixed values as RED)
- `git apply logs/fix.patch; echo EXIT=$?` → EXIT=0
- rebuild (`logs/build-5-positive.log`, targets `MeterTapTest zene MixerMeteringTest`) EXIT=0; `ctest -R '^MeterTapTest$' ... > logs/test-6-positive.log` → EXIT=0

Collateral / siblings:

- `ctest -R '^MixerMeteringTest$' --output-on-failure > logs/test-7-mixer.log` → EXIT=0 (the other direct feed/snapshot consumer, incl. the concurrent-feed latch test)
- `ctest -R '^ControlMeterCommands$' --output-on-failure > logs/test-8-controlmeter.log` → EXIT=8 first run: missing `audiofileprocessor` plugin in this build tree (fixture guard in the test itself, unrelated); after `cmake --build build --target audiofileprocessor -j4` (EXIT=0, `logs/build-6-plugin.log`), rerun `logs/test-9-controlmeter.log` → EXIT=0. This drives `meter.get_state`/`meter.arm` over the control socket against the rebuilt `zene`.
- `zene` rebuilt with the changed header (EXIT=0 in `build-3-green.log` / `build-5-positive.log`), so every includer of `MasterLoudnessTap.h` was recompiled.
- Existing `feedingAnArmedTapAllocatesNothing` still passes inside MeterTapTest: the two added increments and the snapshot retry loop allocate nothing, and snapshot retry happens on control threads only.

Gates:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1; echo EXIT=$?` → EXIT=0, RESULT: PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS; 3 changed files). `MasterLoudnessTap.h/.cpp` are already fork-NEW registered; the test file is inherited and already listed — no registration change needed.

Unverified: local TSan does not run on this box (per brief), so the race
argument is by construction (seqlock + quiesce protocol) plus the deterministic
interleave tests, not a TSan run. The residual documented window (a disarmed
feed's sample-peak store racing a clear) is pre-existing, single-field, and
unchanged; see the header READERS paragraph.

## Self-check

Answers to the `submit_check.py` ASK items, each with the evidence above:

- **The regression test FAILS with the product change reverted and PASSES with
  it.** With the seqlock logic reverted (`git apply -R logs/fix.patch`, seam
  kept), `ctest -R '^MeterTapTest$'` exits 8 with both new tests failing on
  mixed values (`blocks=188 integrated=-inf`; `blocks=188 frames=96000
  integrated=-17.2454`) — `test-5-negative.log`, same as the original RED in
  `test-2-red.log` (EXIT=8). With the patch applied and rebuilt, the same
  command exits 0 (`test-6-positive.log`, and `test-3-green.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** Both
  tests are single-threaded. The interleaving is produced by the test seam
  `setMasterLoudnessTapSnapshotHookForTesting`
  (`include/MasterLoudnessTap.h`, invoked in `snapshot()` at
  `src/core/MasterLoudnessTap.cpp` between the counter loads and the loudness
  loads): the hook runs one whole `reset()` (or one whole `feed()` of an
  injected 100 ms burst) synchronously on the reading thread, between the two
  halves of the very snapshot being asserted. No thread, sleep, or clock is
  involved; the hook is one-shot and disarmed before the read ends.
- **The fix is at the cause and complete: every caller and sibling checked.**
  Cause: unsynchronised multi-field publication in `clearMeasurement()` vs
  `snapshot()`. `clearMeasurement()` has exactly two callers — `reset()`
  (`src/core/MasterLoudnessTap.cpp:113`) and re-arm via `setEnabled(true)`
  (`:95`) — and bracketing it inside the function covers both. Sibling writer
  checked and fixed the same way: `feed()`'s counters + `publish()` stores
  (`:190,194`), covered by the publish-straddle test. Sibling pattern: the
  same seqlock idiom already exists at `plugins/Eq/EqSpectrumView.cpp`
  (`m_publishSequence`). Readers checked: every `snapshot()` caller is on a
  control/GUI thread (`src/core/ControlCommandsMeter.cpp:122`,
  `src/core/ControlCommandsMeterSpeech.cpp:72`), so the retry/yield loop never
  runs on the audio thread; the audio-side cost is two lock-free seq_cst
  increments per enabled period (no allocation/lock/wait/log, and
  `feedingAnArmedTapAllocatesNothing` still passes). The one field deliberately
  left outside the batches, `m_samplePeak` (disarmed-feed update +
  `takeSamplePeak()` consumption), is documented in the header.
- **No collateral damage.** No project/save format, command, schema or undo
  surface changes; no new limit or rejection was added anywhere (the snapshot
  retry accepts the same values as before, just from one side of a batch).
  An uncontended snapshot returns identical values. Evidence: full
  `MeterTapTest` suite passes (19 tests incl. the pre-existing arm/reset/
  silence/level/passivity/allocation tests), `MixerMeteringTest` passes
  (EXIT=0, `test-7-mixer.log`), and the socket-level `ControlMeterCommands`
  passes against the rebuilt `zene` (EXIT=0, `test-9-controlmeter.log`;
  its first EXIT=8 was the missing `audiofileprocessor` plugin in this build
  tree, built and rerun — unrelated to this change).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is
  FIXED and the bug was REAL, shown by the mixed snapshot reproduced before
  the fix (`blocks=188 integrated=-inf`, `test-2-red.log`) from the pre-fix
  code at `clearMeasurement()`/`snapshot()` (see Verdict evidence).

## Other findings

- `feed()`'s sample peak is a load+store (not an atomic max), so two racing
  feeds — or a feed racing `takeSamplePeak()`'s exchange — can lose a peak.
  Single-writer audio thread in production makes this benign today; noted, not
  fixed here (outside this finding).
