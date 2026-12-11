FIXED

# Cluster new-p12-252 - GUI can read a mixed SlicerT playhead snapshot

Verdict: **FIXED**. The finding is real on this branch.

## Evidence (before the fix)

- `plugins/SlicerT/SlicerT.cpp:471-476` (pre-fix) `SlicerT::publishPlayhead` stored
  `m_playheadCurrent`, `m_playheadStart`, `m_playheadEnd` as three separate
  `std::memory_order_relaxed` stores, with no version tying them together.
- `plugins/SlicerT/SlicerT.cpp:478-488` (pre-fix) `SlicerT::pollPlayhead` loaded the three
  atomics separately, relaxed, compared them against the shown tuple, and emitted
  `isPlaying(current, start, end)`. A poll between the stores therefore combined the new
  publication's current with the previous publication's start/end.
- Writers: `playNoteImpl` publishes at every exit (`SlicerT.cpp:194,207,238,250,291,293`
  pre-fix; a sounding slice publishes `(currentNote, sliceStart, sliceEnd)`, every other exit
  the stop tuple `(-1, 0, 0)`), and `deleteNotePluginData` publishes the stop tuple. The reader
  is the view's 20 ms `QTimer` (`plugins/SlicerT/SlicerTView.cpp:67-69` connecting to
  `pollPlayhead`), and the receiver draws exactly those three values as the highlighted slice
  and playhead line (`plugins/SlicerT/SlicerTWaveform.cpp:90,294-304`).
- Sibling checked and not affected: `AudioFileProcessor` also polls a playhead from a timer
  (`plugins/AudioFileProcessor/AudioFileProcessor.cpp:282-294`), but it publishes one atomic
  frame count - a single value cannot be mixed across publications.

## The fix

A versioned snapshot (seqlock discipline) in the same two files; no signal, parameter, saved
state, command or undo change.

- `plugins/SlicerT/SlicerT.h:178` adds `std::atomic<std::uint64_t> m_playheadSequence` beside
  the three existing value atomics (`:179-181`); `:174` declares `tryReadPlayhead`.
- `plugins/SlicerT/SlicerT.cpp:486-507` `publishPlayhead` claims the version with a
  compare-exchange (even -> odd), stores current/start/end, then stores the even successor with
  release ordering. The compare-exchange claim matters because notes of one instrument render
  on several engine threads at once (the same fact `SamplerVoicePool.h` documents for the
  sampler): two publishers can now never hold the version at the same time, so their stores
  cannot interleave into one tuple. The loser of the claim spins only over the winner's three
  stores - no allocation, free, lock, wait-for-callback or log on the render path.
- `plugins/SlicerT/SlicerT.cpp:509-526` `tryReadPlayhead` accepts a tuple only when the
  sequence is even and unchanged across the three loads, with an acquire fence before the
  re-check; it retries at most four times and then reports no tuple.
- `plugins/SlicerT/SlicerT.cpp:528-539` `pollPlayhead` emits only an accepted tuple that
  differs from the shown one; a poll that catches a publication in flight emits nothing that
  tick and the 20 ms timer retries. Coalescing (emit only on change) is unchanged.
- `plugins/SlicerT/SlicerT.cpp:47-51` `static_assert`s both atomics are always lock-free, so
  the scheme cannot silently become a locking one on a supported platform.
- All seven publish call sites and the single emit site are unchanged; every exit of
  `playNoteImpl` and `deleteNotePluginData` still publishes exactly the tuple it published
  before, bit-for-bit (the values are still the same three floats; only the version guard is new).

### Concurrency argument (and its limit)

Single claimant at a time follows from the CAS: only the thread that moved the sequence from
even to odd stores values, and it stores the even successor (release) after the value stores.
A reader that sees that even value with acquire ordering, and then re-reads the same value,
has loaded the three values of that one publication, because no other store to them can occur
while the version is unchanged (the next publisher must first claim odd). Float/uint64 atomic
loads and stores also keep this free of C++ data races. Local TSan does not run on this box,
so the argument above is the evidence for the threaded case; the deterministic test below
covers the exact mid-publish interleaving on one stack, and the family tests cover the
render thread end to end. A poll tick can be skipped under contention - the playhead is a
20 ms display poll, so the next tick delivers the current tuple; nothing blocks.

## Regression test

`tests/src/plugins/SlicerTPlayheadSnapshotTest.cpp`, target `SlicerTPlayheadSnapshotTest`
(registered in `tests/CMakeLists.txt`; the plug-in's own sources are compiled into the test
binary with `LMMS_TESTING`, the `SlicerTSliceDetectionTest` shape, so the shipping publish/poll
code runs - not a copy).

Determinism: no thread, sleep or clock. The `LMMS_TESTING` hook
(`plugins/SlicerT/SlicerT.h:177,187`; invoked at `SlicerT.cpp:503`, between the current store
and the start store - the exact boundary the finding names) polls synchronously inside the
publication, which is the GUI timer landing mid-publish made deterministic on one stack.

| case | what it drives | what it asserts |
| --- | --- | --- |
| `pollInTheMiddleOfAPublishEmitsNothing` (`:157`) | seed slice A `(0.375, 0.25, 0.5)`, poll inside the publish of B `(0.75, 0.5, 1.0)`, then poll inside the publish of the stop tuple `(-1, 0, 0)` | 0 emissions during either mid-publish poll (`:186`, `:212`); the following poll emits exactly B, then exactly the stop tuple, each coherent |
| `soundingSliceNotePublishesOneCoherentTuple` (`:226`) | one real rendered period of slice note index 1 (`0.25..0.5`) via `NotePlayHandle::play`, poll inside its publish | 0 emissions at the hook (`:251`); the next poll emits one tuple with `start == 0.25`, `end == 0.5` and current inside the slice |

Test matrix coverage: normal path (seed poll, B poll, rendered note poll), failure path
(poll catches a publication in flight -> no emission that tick, next tick emits the whole
tuple - both transitions, active->active and active->stop), reconfiguration (the published
slice changes A -> B -> stop and the slices themselves come from `loadSettings`), exhaustion
(the reader is bounded: four attempts then a skipped tick, exercised by the hook poll
returning on the publishing stack instead of spinning - a spinning reader would deadlock the
test), audio-thread constraints (publish is CAS + three relaxed stores + one release store,
asserted lock-free at compile time; the existing allocation assertions in
`SlicerTPlayheadTest` still pass in the family run), platforms (standard C++20 atomics only,
no OS or Qt-version-specific API).

## Commands and EXIT codes (logs in `.../new-p12-252.r1/logs`)

| # | command | log | EXIT |
|---|---------|-----|------|
| 1 | `cmake --build build --target SlicerTPlayheadSnapshotTest slicert -j4` (before the tree knew the new target) | `build-1.log` | 2 |
| 2 | `cmake -S . -B build` (refused by the lane guard: configuring is the parent's job) | `configure-1.log` | 97 |
| 3 | `cmake --build build --target SlicerTSliceDetectionTest -j4` (triggers the build system's own reconfigure; new target now exists) | `build-2.log` | 0 |
| 4 | `cmake --build build --target SlicerTPlayheadSnapshotTest slicert -j4` | `build-3.log` | 0 |
| 5 | `ctest -R '^SlicerTPlayheadSnapshotTest$' --output-on-failure` from `build/tests` (first green attempt: the rendered-note case published nothing because the fixture had not installed the instrument on its track) | `test-1-green.log` | 8 |
| 6 | fixture fixed to install via `InstrumentTrack::setInstrumentForTest`; rebuild | `build-4.log` | 0 |
| 7 | `ctest -R '^SlicerTPlayheadSnapshotTest$' --output-on-failure` | `test-2-green.log` | 0 |
| 8 | `cmake --build build --target zene slicert SlicerTPlayheadTest SlicerTWaveformTest SlicerTSliceDetectionTest SlicerTZoomTest SlicerTSampleSwapGuiTest SlicerTSliceControlsTest -j4` (every target including the changed header) | `build-5-family.log` | 0 |
| 9 | `ctest -R 'SlicerT' --output-on-failure` | `test-3-family.log` | 0 (7/7) |
| 10 | RED mutant: `publishPlayhead` reverted to the pre-fix three unguarded stores (hook kept between the first and second store); `git diff -- plugins/SlicerT/SlicerT.cpp > mutant-red.patch`, rebuild | `build-6-red.log` | 0 / 0 |
| 11 | RED run `ctest -R '^SlicerTPlayheadSnapshotTest$' --output-on-failure` | `test-4-red.log` | **8** |
| 12 | restore the green file (`cp` from the saved copy), rebuild, rerun | `build-7-green-again.log`, `test-5-green-again.log` | 0 / 0 |
| 13 | literal procedure 4b: `git diff -- plugins/SlicerT/SlicerT.cpp plugins/SlicerT/SlicerT.h > fix.patch` then `git apply -R fix.patch`, rebuild | `build-8-4b-revert.log` | 0 / 0 / **2** |
| 14 | with the whole patch reversed, `ctest -R '^SlicerTPlayheadSnapshotTest$' --output-on-failure` runs the stale green binary (the seam is part of the product change, so the test cannot rebuild) | `test-6-4b-revert-stale.log` | 0 |
| 15 | `git apply fix.patch`, rebuild, rerun | `build-9-4b-restore.log`, `test-7-4b-restore.log` | 0 / 0 / 0 |
| 16 | `bash tests/all-sources-reproduce.sh` | `allsources-1.log` | 0 (`REPRODUCES`) |
| 17 | `python3 .../qwen/feature_check.py <worktree>` | `feature-check-1.log` | 0 |
| 18 | final rebuild `cmake --build build --target zene slicert SlicerTPlayheadTest SlicerTPlayheadSnapshotTest SlicerTWaveformTest SlicerTSliceDetectionTest SlicerTZoomTest SlicerTSampleSwapGuiTest SlicerTSliceControlsTest -j4` and family `ctest -R 'SlicerT'` | `build-10-final.log`, `test-8-family-final.log` | 0 / 0 (7/7) |

RED output (`test-4-red.log`), both cases fail at the mid-publish emission assertion - in the
mutant the poll inside the publication emits the mixed tuple (new current against the previous
start/end):

```
FAIL!  : SlicerTPlayheadSnapshotTest::pollInTheMiddleOfAPublishEmitsNothing() Compared values are not the same
   Actual   (emittedDuringPublish): 1
   Expected (0)                   : 0
   Loc: [../../tests/src/plugins/SlicerTPlayheadSnapshotTest.cpp(186)]
FAIL!  : SlicerTPlayheadSnapshotTest::soundingSliceNotePublishesOneCoherentTuple() Compared values are not the same
   Actual   (emittedDuringPublish): 1
   Expected (0)                   : 0
   Loc: [../../tests/src/plugins/SlicerTPlayheadSnapshotTest.cpp(251)]
Totals: 2 passed, 2 failed, 0 skipped, 0 blacklisted
```

The literal whole-patch reversal (#13-14) is recorded because the procedure names it. On its
own it proves nothing here: reversing the product patch also removes the test seam, so the
test does not rebuild (EXIT 2) and the stale binary passes. The mutant (#10-11) is the proof
that the test catches the defect: it restores exactly the pre-fix publication behaviour while
keeping the seam, and the test fails.

Gates (#17), EXIT 0: `RESULT: PASS` - all eight rows PASS (`fork-sources`,
`all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`,
`doc-figures`, `complexity`, `file-length`).

Registration: `tests/src/plugins/SlicerTPlayheadSnapshotTest.cpp` is in
`tests/fork-sources.txt` and `tests/all-sources.txt` (the latter verified by its own recipe,
#16); the changed inherited files `plugins/SlicerT/SlicerT.cpp`, `plugins/SlicerT/SlicerT.h`
and `tests/CMakeLists.txt` carry new-p12-252 reasons in `tests/upstream-modifications.txt`.
All three list files end with a newline.

## Self-check

- **The regression FAILS with the product behaviour reverted and PASSES with the fix.**
  RED mutant (pre-fix stores, seam kept): `ctest -R '^SlicerTPlayheadSnapshotTest$'` EXIT=8,
  both cases failing at `:186` / `:251` (`test-4-red.log`). GREEN: EXIT=0
  (`test-2-green.log`, `test-5-green-again.log`, `test-7-4b-restore.log`). The literal
  patch reversal is rows #13-15 above, including its known stale-binary artefact.
- **The test is deterministic.** No wall-clock timing, sleep, thread or race: the
  mid-publish poll is a synchronous re-entrant call from the `LMMS_TESTING` hook placed
  between the first and second store inside `publishPlayhead` (`SlicerT.cpp:503`), the
  rendered-note case is one driven period, and every tuple uses exact binary fractions.
  No skip was added anywhere (0 skipped in every run above).
- **The fix is at the cause and complete.** Publication and poll are the only writer/reader
  of the three playhead atomics (seven publish call sites, one emit site, all checked at
  `SlicerT.cpp:202,215,246,258,299,301,322,538`); both now go through the version. The CAS
  claim also covers the multi-writer case (notes on several engine threads), which a plain
  single-writer seqlock would not. The sibling `AudioFileProcessor` playhead is a single
  atomic and needs no change. Changed header and definition went together; every target
  including `SlicerT.h` was rebuilt (#8, #18).
- **No collateral damage.** The three published floats, the `isPlaying` signature
  (`SlicerT.h:55`), the shown-tuple coalescing, save/load (`saveSettings`/`loadSettings`
  untouched) and all rendered audio are unchanged; old projects load exactly as before. The
  only new limits are internal: the reader's four bounded attempts (a skipped display tick,
  not a rejected publication) and the static lock-free requirements. No command was added,
  so the ControlCommandsSnapshot canary does not move.
- **Realtime/undo/commands.** On the render path `publishPlayhead` is one CAS claim loop
  (spins only over a sibling publisher's three stores), three relaxed stores, one release
  store and an empty hook call in shipping builds: no allocation, free, mutex, log or
  allocating Qt call. The hook member and test wrappers exist only under `LMMS_TESTING`.
  Undo is untouched (no model or command changed).
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the verdict is FIXED with the pre-fix
  evidence at the top of this report.
- **Gates and completion check.** `feature_check.py` EXIT=0, all rows PASS (#17).
  `python3 .../qwen/submit_check.py <worktree> new-p12-252` (`submit-check-1.log`) EXIT=0,
  `RESULT: PASS - submit` (commits, clean tree, report, tests registered, gates all PASS).
  Its five ASK items are the five bullets above, answered from the logs named there; the
  proof manifest for this run is `new-p12-252.r1/logs/proof.json`.

## Other findings

- The lane build tree refused a direct `cmake -S . -B build` (bunny-guard, EXIT=97, log
  `configure-1.log`); building any existing target regenerated the tree and created the new
  test target. Noted for the next lane that adds a test target.
- `SlicerTPlayheadTest::aSoundingSliceNoteEmitsItsPlayheadFromTheGuiThreadOnly` still carries
  its pre-existing bounded `QTest::qWait(120)` for a real timer tick (documented in
  cluster-4468's report). Unchanged here; the new test has no wall-clock dependency.
