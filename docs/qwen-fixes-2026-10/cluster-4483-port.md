FIXED

# Cluster 4483-port — sample-accurate ramps miss global and Pattern Store automation

## Verdict evidence: REAL, both halves (a port)

This is a port of commit `ee28578996` ("fix(4483): publish sample-accurate
ramps for global and Pattern Store automation", branch `bugs/qwen-4483`),
found this session with `git log --all --grep=4483`; it is **not** an ancestor
of this branch (`git merge-base --is-ancestor ee28578996 HEAD` EXIT=1). The
original fix was adapted to this tree, not cherry-picked: this tree's
`buildAutomationRamps` had been refactored into `deliverClipRamp` /
`forEachRampClip` helpers with a latency snapshot, a jump splice
(new-p11-66) that explicitly skipped the global track, and
`PatternTrack::patternNumber()` (cluster 5212) replacing `patternIndex()`.

Pre-fix, on this tree:

- `Song::processNextBuffer` builds the playback `trackList` as `tracks()` in
  Song mode (`src/core/Song.cpp:568`) and a single song-side `PatternTrack`
  in Pattern mode (`src/core/Song.cpp:575`), then calls
  `buildAutomationRamps(trackList, ...)` (`src/core/Song.cpp:620`). That
  publish walked only that list, keeping Automation/HiddenAutomation tracks.
- The per-tick read the ramp must mirror resolves more / other containers:
  `Song::fillAutomatedValues` gathers `m_globalAutomationTrack` first, then
  `tracks()` (`src/core/Song.cpp:2066-2072` post-fix; the global track is a
  hidden track that is not in `tracks()`), and `Song::processAutomations`
  switches the container to `Engine::patternStore()` in Pattern mode
  (`src/core/Song.cpp:802`) with `clipNum` from
  `patternTrack->patternNumber()`, whose read addresses the active pattern's
  clip at `time + ticksPerBar * clipNum`, clamped to the pattern length
  (`src/core/PatternStore.cpp:234-248`).
- A `Linear` clip resolves `sampleAccurate()` by default
  (`include/AutomationClip.h`, `RampSetting::Default`), including on the
  global track and in the Pattern Store. So a sample-accurate clip on either
  container was applied per tick but never published a per-sample ramp —
  reproduced RED below: no ramp published for the global clip
  (`model.automationRamp() == nullptr` after `buildAutomationRamps`), and
  none for the active pattern's clip in Pattern playback.

## Fix

`src/core/Song.cpp` + `include/Song.h` only (no new commands, no save-format
change). The existing per-clip publish (`deliverClipRamp`: latency
gate/shift, sample-accurate opt-in, one `RenderLock` try-lock,
`AutomationMode::Off` gate, per-target pre-first prefix) is unchanged and now
shared by three walks, in the per-tick read's order:

1. Song container (`!Pattern && !MidiClip`, which is what
   `processAutomations` switches on; a direct caller at `PlayMode::None`
   passes the song list and gets this container): the global automation
   track first, skipped if the caller already listed it, then the caller's
   `trackList` — so a song clip overwrites a global one on the same model
   exactly as `fillAutomatedValues` does (`src/core/Song.cpp:1973-1986`).
2. Pattern container (Pattern mode only): `publishPatternStoreRamps`
   (`src/core/Song.cpp:1892`) walks the PatternStore's automation tracks'
   clips at the active pattern's `clipNum`, read at the pattern-relative
   block start via `patternStoreReadTime` (`src/core/Song.cpp:1862`, the
   clipNum-bars offset + length clamp `PatternStore::fillAutomatedValues`
   uses). `clipNum` comes from `patternClipNumFor` (`src/core/Song.cpp:1874`):
   the playback `PatternTrack`'s `patternNumber()` — an unregistered track
   publishes nothing (cluster 5212 parity, not pattern zero) — falling back
   to the store's current pattern for a direct caller with no
   `PatternTrack`, as the original fix did.
3. Jump siblings (this tree's splice, which postdates the original parent):
   - The global track is no longer skipped by the splice:
     `AutomationRampSplice::skipTrack` is removed (`include/Song.h:94`) and
     its check in `spliceAutomationRampLocked`
     (`src/core/Song.cpp:2008`). The skip existed only because the block
     build did not walk the global track; now that it does, a held global
     target gets the destination curve like every other target.
   - `Song::fillAutomatedValuesSpliced` (`src/core/Song.cpp:2026`) now
     carries a jump's splice request on the PatternStore read as well
     (Pattern playback), with the same `patternStoreReadTime` addressing.
     A pattern loop wrap is the routine jump of that mode, and without this
     the newly published pattern ramps would hold flat for the rest of a
     wrap-crossing block. Gating stays on the container: a song-nested
     `PatternClip` is reached through the nested PatternStore read with no
     splice request, so it still gets no splice tail (round 2 below gives it
     its block ramp from the build; a mid-block transport jump holds it).

Realtime: nothing is built and nothing allocates — the added walks iterate
existing track vectors by reference (`forEachRampClipInTrack`,
`src/core/Song.cpp:1752`; `track->numOfClips()` guards the pattern clip
index), and the per-clip body keeps its fixed-capacity stack `AutomationRamp`
and its single `RenderLock` try-lock. The null guard in
`isPlayingAutomationTrack` is the only other behavioural touch.

Deliberately not changed in round 1 (closed in round 2, below): a
`PatternClip` occurrence nested in a song still got no ramp, and
`automation.ramp_set` refused pattern clips. MidiClip playback is still
unchanged (no global/nested walk, matching `processAutomations`).

## Regression tests

Four deterministic slots driving the direct `buildAutomationRamps` /
`processNextBuffer` seams after `AutomatableModel::incrementPeriodCounter()`
(no playback thread, no sleeps, no wall clock). Bodies live in
`tests/src/core/AutomationPreFirstValueTestParts1.h` (declarations in
`AutomationPreFirstValueTest.cpp`), split in the repo's established
`*TestParts1.h` pattern so the host file stays under the 500-code-line
file-length ratchet — see the gate note under Commands.

- `aGlobalAutomationClipPublishesASampleAccurateRamp` (Parts1.h:39): Linear
  clip on `globalAutomationTrack()`; positive control `automatedValuesAt`
  resolves 0.25; ramp published with `valueAt(0) == 0.25`; precedence parity
  — a song-track clip at 0.75 on the same model wins in both reads.
- `aGlobalClipFollowsALoopWrapAtSamplePrecision` (Parts1.h:86): the same
  clip through a real `processNextBuffer` loop wrap (900 BPM rig from
  `AutomationRampJumpSupport.h`); frames before the wrap follow the curve
  at the block start tick, frames from the wrap on follow the loop-start
  curve — fails if the splice still skips the global track.
- `aPatternStoreClipPublishesARampOnlyInPatternMode` (Parts1.h:134):
  Linear clip in the PatternStore at a non-zero pattern index; song mode
  publishes nothing for it (but does publish the global control clip);
  Pattern playback of the active pattern publishes it at the
  pattern-relative value while the global-only model gets nothing
  (per-tick parity); an inactive pattern publishes nothing. State sequence:
  stopped → pattern-active → pattern-inactive → stopped.
- `aPatternClipFollowsThePatternWrapAtSamplePrecision` (Parts1.h:205):
  Pattern playback starting one tick before the pattern's length; the
  period wraps inside the block, and the ramp tail follows the pattern
  curve from its start (0.25 rising) instead of holding the pre-wrap 0.75.

Test matrix: normal path (global ramp + precedence; active-pattern ramp);
failure (RED below, and the 4b revert); exhaustion/bounds (unchanged —
`SampleAccurateAutomationTest`'s capacity/refusal and zero-allocation slots
still pass, and the pattern walk refuses a `clipNum` past a track's clips);
reconfiguration (active-pattern switch mid-test, song↔pattern container
switch, loop wrap in both modes); audio-thread (no allocation, lock, log or
container on the added walks; the 64-block allocation probe passes);
platform (Qt5/6-common C++20 only, no new APIs; built here with -j4).

## Commands run (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/4483-port.r2/logs/`)

| # | command | EXIT | log |
|---|---|---|---|
| 1 | `cmake --build build --target AutomationPreFirstValueTest -j4` (tests first, no product change) | 0 | build-1-red.log |
| 2 | `cd build/tests && ctest -R '^AutomationPreFirstValueTest$' --output-on-failure` — **RED**: global slot `'ramp != nullptr' returned FALSE`, pattern slot failed at its song-mode global control; 12 passed, 2 failed | 8 | test-1-red.log |
| 3 | `cmake --build build --target zene AutomationPreFirstValueTest -j4` (with fix) | 0 | build-2-green.log |
| 4 | same ctest — **GREEN** | 0 | test-2-green.log |
| 5 | `cmake --build build --target AutomationPreFirstValueTest -j4` (wrap slots added) | 0 | build-3-wrap-tests.log |
| 6 | same ctest — wrap slots pass | 0 | test-3-wrap-green.log |
| 7 | `cmake --build build --target zene SampleAccurateAutomationTest AutomationRampJumpTest AutomationRampSeekTest AutomationRenderLockTest AutomationTrackTest AutomationRenderAllocationTest AutomatableModelTest -j4` | 0 | build-4-family.log |
| 8 | `ctest -R 'SampleAccurateAutomationTest\|AutomationRampJumpTest\|…\|AutomationPreFirstValueTest'` — 8/8 pass | 0 | test-4-family.log |
| 9 | `ctest -R 'AutomationDocsAgree' --output-on-failure` | 0 | test-5-docs.log |
| 10 | `python3 …/feature_check.py <worktree>` — 1st run: file-length FAIL (`AutomationPreFirstValueTest.cpp` grew to 574 code lines) | 1 | feature-check-1.log |
| 11 | split the four slots into `AutomationPreFirstValueTestParts1.h` (+ registrations); rebuild target | 0 | build-5-parts.log |
| 12 | same ctest (Parts split) — pass | 0 | test-6-parts-green.log |
| 13 | feature_check — file-length PASS, fork/all-sources FAIL (new file untracked, so the `git ls-files` recipe cannot derive it) | 1 | feature-check-2.log |
| 14 | `git add <the 7 changed paths>` (explicit paths), then feature_check — **RESULT: PASS**, all 8 rows | 0 | feature-check-3.log |

### Step 4b — the tests catch the bug

| command | EXIT | log |
|---|---|---|
| `git diff --cached -- src/core/Song.cpp include/Song.h > …/logs/fix.patch && git apply -R …/logs/fix.patch` (12875 bytes; `--cached` because the fix was staged) | 0 | — |
| `cmake --build build --target zene AutomationPreFirstValueTest -j4` | 0 | build-6-reverted.log |
| `ctest -R '^AutomationPreFirstValueTest$'` — **FAILS**: all four new slots, `Totals: 12 passed, 4 failed` | 8 | test-7-reverted.log |
| `git apply …/logs/fix.patch`, re-stage; `git diff --cached` byte-compare with fix.patch (`cmp`) | 0 (cmp EXIT=0) | fix-restored-check.patch |
| rebuild `zene AutomationPreFirstValueTest` | 0 | build-7-restored.log |
| same ctest — **PASSES** | 0 | test-8-restored.log |
| family ctest (7 tests, restored tree) | 0 | test-9-family-restored.log |

## Round 2 — review checkpoint (nested walk, wrap knots, surface contract)

Round 1 was sent back for three gaps; round 2 closes them on top of it,
keeping the verified global + Pattern-mode walks above unchanged.

- **(A) Song-nested walk** (`src/core/Song.cpp`, `publishNestedPatternRamps`):
  in `buildAutomationRamps`' track-list walk, at each `PatternTrack`'s turn
  (song container only — not Pattern or MidiClip playback), every
  `PatternClip` occurrence overlapping the block publishes its pattern's
  store clips at `patIndex * ticksPerBar + min(blockStart - occurrence.start,
  occurrence.length) % patternLengthTicks` — exactly the per-tick nested
  addressing in `src/core/TrackContainer.cpp:612-614`. `patIndex` comes from
  `patternNumber()` (nullopt publishes nothing, cluster 5212 parity); a store
  track with `patIndex >= numOfClips` is skipped; overlapping is the
  span-touch test the gather uses. It runs after the global pre-walk, so
  precedence on a shared model matches the gather order.
- **(B) Wrap-aware knots** (`src/core/AutomationClip.cpp`, `include/AutomationClip.h`):
  `writeBlockRamp` computes the pattern length in ticks once when
  `isInPattern()` (clipNum from `startPosition() / ticksPerBar`, length via
  `Engine::patternStore()->lengthOfPattern`, guarded > 0) and passes it to
  `addRampKnot`, which reduces the knot modulo that length — a block crossing
  a nested (or Pattern-mode) wrap steps to the curve start instead of holding
  the last node. The transport jump splice for seeks/play-position wraps is
  unchanged and still rides the song/global/Pattern-playback reads.
- **(C) Surface contract flipped**: `rampCanServe` is now `sampleAccurate()`
  alone (`src/core/ControlCommandsAutomationRamp.cpp`), and the `isInPattern`
  `ramp_set` refusal is removed, so `sample`/`block` for a pattern clip both
  go through the changed/journal path. Moved together in this commit:
  `SampleAccurateAutomationTest::aPatternClipReportsAndAcceptsBlockMode`
  (rewritten: pattern clip reports `sample`, a `block` request changes with
  one checkpoint, `control.undo` restores `sample`), `docs/SAMPLE-ACCURATE-AUTOMATION.md`
  item 2, `docs/KNOWN-LIMITATIONS.md` (both places), `docs/FEATURE-LIST-0.3.0.md`
  row 9, the manual paragraph, the item-2 comment in
  `src/core/ControlReversibilityTableAutomationRamp.cpp` (comment only — the
  row's class/reason/mechanism strings are untouched, so no canary moves),
  `docs/AUTOMATION-MODES.md`'s superseded note, the pinned statements in
  `tests/automation-docs-agree.py` (including its self-test control), and the
  comment in `tests/CMakeLists.txt`.
- **(D) Registration**: reason lines added to `tests/upstream-modifications.txt`
  for `AutomationClip.cpp`, `AutomationClip.h`, `ControlCommandsAutomationRamp.cpp`
  and the new `Song.cpp` walk; the three new test slots reuse
  `AutomationPreFirstValueTestParts1.h` — no new files.

New regression slots (all in Parts1.h, declarations in the host test): the
nested positive (+ wrap leg), the direct wrap-knot slot, and the
no-pattern-number sibling. Round-2 commands (logs in the same log folder;
numbering restarted for this round):

| command | EXIT | log |
|---|---|---|
| `cmake --build build --target AutomationPreFirstValueTest SampleAccurateAutomationTest -j4` (tests first) | 0 | build-1-red.log |
| `ctest -R 'AutomationPreFirstValueTest\|SampleAccurateAutomationTest'` — **RED**: nested `'ramp != nullptr' returned FALSE`, wrap frame 62 reads 0.75, pattern mode reported `"block"` vs expected `"sample"` | 8 | test-1-red.log |
| `cmake --build build --target zene AutomationPreFirstValueTest SampleAccurateAutomationTest -j4` (with fix) | 0 | build-2-green.log |
| `ctest -R 'AutomationPreFirstValueTest\|SampleAccurateAutomationTest\|AutomationRampJumpTest\|AutomationRampSeekTest\|AutomationDocsAgree'` — 6/6 pass | 0 | test-2-green.log |
| 4b: `git diff -- <5 product files> > logs/fix.patch && git apply -R logs/fix.patch`; rebuild targets | 0 / 0 | build-3-reverted.log |
| 4b ctest (reverted) — **FAILS**: same three assertions as RED | 8 | test-3-reverted.log |
| 4b: `git apply logs/fix.patch`; rebuild `zene` + targets | 0 / 0 | build-4-restored.log |
| 4b ctest (restored) — 6/6 pass | 0 | test-4-restored.log |
| `ctest -R 'Automation'` — 25/25 pass (family targets built first, build-5) | 0 | test-6-automation-family.log |
| `python3 …/feature_check.py <worktree>` — RESULT: PASS, all 8 rows | 0 | feature-check-1.log |

## Round 3 — review checkpoint (nested transport-jump splice, wrapped pre-first)

Round 2 was sent back for two concrete gaps; round 3 closes them on top of
the verified global and Pattern-mode walks.

- **(A) Song-nested transport-jump splice** (`src/core/TrackContainer.cpp:616-635`):
  `collectAutomatedValues` now forwards an active `AutomationRampSplice` to the
  nested PatternStore read of a song `PatternClip` occurrence, using the same
  nested addressing the normal read uses (`patTime` already clamped/modulo the
  pattern length, then `patIndex` bars in). The specialized path gathers into
  the existing `inner` scratch (no allocation) and calls
  `collectAutomatedValues(..., splice)`, so `Song::spliceAutomationRampLocked`
  runs under each nested clip's existing lock and rebases its targets to the
  destination pattern curve from the jump frame on. With no splice request the
  old `PatternStore::fillAutomatedValues` path is unchanged. The obsolete
  "nested read carries no splice request" comment in
  `Song::spliceAutomationRampLocked` was corrected and the documented limit in
  `docs/SAMPLE-ACCURATE-AUTOMATION.md` item 2 was closed.
- **(B) Wrapped pre-first values per target**
  (`include/AutomationRamp.h:95-116`, `src/core/AutomationRamp.cpp`,
  `src/core/AutomationClip.cpp:1079-1085`, `src/core/Song.cpp:1805-1839`):
  `addRampKnot` marks every knot whose (pattern-wrapped) curve tick is before
  the first node as pre-first in the ramp (a fixed 32-bit mask, cleared on
  `reset`/`holdFrom`, copied through `spliceFrom`). `deliverToTargets` now
  overrides all marked knots with `AutomationRamp::setPreFirstValue()` for a
  target whose authored initial value differs, instead of the single unwrapped
  `firstNodeFrame` prefix that was zero for a block starting past the first
  node. A pattern wrap that lands in the pre-first region mid-block therefore
  holds each target's own initial value; the existing unwrapped-prefix
  behaviour is unchanged and `writeBlockRamp`'s `firstNodeFrame` output stays
  intact for its callers/tests. Docs update: `AutomationRamp.h`/`SAMPLE-ACCURATE-AUTOMATION.md`
  ramp size 536 bytes, `AutomationClip.h` comment on per-knot pre-first marks.

New regression slots (`tests/src/core/AutomationPreFirstValueTestParts2.h`,
declarations in `AutomationPreFirstValueTest.cpp`, registered in
`tests/fork-sources.txt` and `tests/all-sources.txt`):

- `aSongNestedPatternClipFollowsALoopWrapAtSamplePrecision`: real
  `processNextBuffer` with a 900 BPM song loop 100-500, a song-nested
  `PatternClip` occurrence of a PatternStore Linear clip; asserts the ramp
  before the wrap follows the pre-jump nested curve and every frame from the
  wrap follows the destination pattern curve at ticks 100+ (RED frame 62 read
  0.72497451, expected 0.625).
- `aPatternWrapKeepsEachTargetsOwnPreFirstValue`: two targets with initial
  values 0.72 and 0.35 on one pattern clip whose first node is at tick 50;
  block starts at pattern tick 190 and wraps at frame 123; asserts before-wrap
  both hold the curve's last value and after-wrap each target holds its own
  initial value (RED frame 123: second target read 0.72, expected 0.35).

Test matrix (round 3): normal path (nested loop splice destination curve;
two-target wrapped pre-first); failure (RED below and 4b revert); exhaustion /
bounds (ramp capacity/refusal and allocation probe slots in
`SampleAccurateAutomationTest` remain green; mask bounded to 32 knots by
static_assert); reconfiguration (loop wrap mid-block and pattern wrap
mid-block, Pattern playback set/release; song↔pattern container modes);
audio-thread (mask and `setPreFirstValue` are fixed-size in-place loops, no
allocation/lock/log; nested splice uses existing scratch and existing clip
lock); platform (C++20 + Qt5/6-common only, no new OS API, built here with
-j4; not built on Windows/macOS this session).

Round-3 commands (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/4483-port.r3/logs/`):

| command | EXIT | log |
|---|---|---|
| `cmake --build build --target AutomationPreFirstValueTest -j4` (tests first) | 0 | build-1-red.log |
| `cd build/tests && ctest -R '^AutomationPreFirstValueTest$' --output-on-failure` — **RED**: 19 passed, 2 failed (nested tail 0.72497451 vs 0.625; wrapped second target 0.72 vs 0.35) | 8 | test-1-red.log |
| `cmake --build build --target zene AutomationPreFirstValueTest -j4` (with fix) | 0 | build-2-green.log |
| same ctest — **GREEN** | 0 | test-2-green.log |
| `cmake --build build --target zene AutomationPreFirstValueTest SampleAccurateAutomationTest AutomationRampJumpTest AutomationRampSeekTest AutomationRenderLockTest AutomationRenderAllocationTest AutomationTrackTest AutomatableModelTest PhaseDSidechainTest -j4` (header dependents rebuilt) | 0 | build-3-family.log |
| `ctest -R '^(AutomationPreFirstValueTest\|SampleAccurateAutomationTest\|AutomationRampJumpTest\|AutomationRampSeekTest\|AutomationRenderLockTest\|AutomationRenderAllocationTest\|AutomationTrackTest\|AutomatableModelTest\|PhaseDSidechainTest\|AutomationDocsAgree)$'` — 10/10 pass | 0 | test-3-family.log |
| 4b: `git diff -- include/AutomationRamp.h src/core/AutomationRamp.cpp include/AutomationClip.h src/core/AutomationClip.cpp src/core/Song.cpp src/core/TrackContainer.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 | fix.patch |
| 4b revert rebuild: `cmake --build build --target zene AutomationPreFirstValueTest -j4` | 0 | build-4-reverted.log |
| 4b revert ctest — **FAILS**: same two assertions, 19 passed / 2 failed | 8 | test-4-reverted.log |
| 4b restore: `git apply .../logs/fix.patch` | 0 | fix.patch |
| 4b restore rebuild: `cmake --build build --target zene AutomationPreFirstValueTest -j4` | 0 | build-5-restored.log |
| 4b restore ctest — **GREEN** | 0 | test-5-restored.log |
| final family ctest (same 10) — 10/10 pass | 0 | test-6-family-restored.log |
| `python3 .../feature_check.py <worktree>` — FAIL only because the new Parts2 header was untracked (`all-sources-reproduce` header recipe derives it from git ls-files) | 1 | feature-check-1.log |
| `git add <explicit 12 paths>` then feature_check — **RESULT: PASS**, all 8 rows | 0 | feature-check-2.log |

## Self-check

- **Round 3 ASK evidence (fails without / passes with, deterministic, cause).**
  RED test-1-red.log EXIT=8 and 4b reverted test-4-reverted.log EXIT=8 both
  fail the two new round-3 slots at
  `AutomationPreFirstValueTestParts2.h(102)` and `(168)`; restored
  test-5-restored.log EXIT=0; final family test-6-family-restored.log EXIT=0.
  Deterministic: direct `buildAutomationRamps` / real `processNextBuffer`
  seams with explicit 900 BPM tempo, fixed loop geometry, injected Linear
  curve nodes and `incrementPeriodCounter()`, no sleeps, wall clock or threads.
  At the cause and complete: nested splice forwarding is in the one nested
  read (`TrackContainer.cpp:616-635`) and reuses the same store addressing as
  `Song::fillAutomatedValuesSpliced`; `spliceAutomationRampLocked` is the only
  destination-ramp producer. Pre-first marking is in the one knot writer
  (`AutomationClip::addRampKnot`), delivered by the one multi-target publisher
  (`Song::deliverToTargets`), with `reset`/`holdFrom`/`spliceFrom` in
  `AutomationRamp.cpp` updated so the mask cannot go stale; `writeBlockRamp`'s
  `firstNodeFrame` API and unwrapped-prefix tests still pass. No allocation in
  the new nested gather path or mask override; the allocation probe remains
  green. No serialization, command, undo-step or reversibility-table change in
  round 3; old projects load/render as before; full 10-test automation family
  and feature_check-2.log (all 8 rows PASS) are green.
- **Fails without the fix, passes with it.** RED (tests before product):
  test-1-red.log EXIT=8. 4b: reverted test-7-reverted.log EXIT=8 (4 failed,
  12 passed — the failing assertions are the four new slots quoted above);
  restored test-8-restored.log EXIT=0, with `cmp` EXIT=0 proving the
  restored product diff is byte-identical to fix.patch.
- **Deterministic.** No wall clock, sleeps or threads: the slots build
  tracks/clips/models on the stack, inject constant curves, set play mode
  and pattern index explicitly, increment the period counter themselves and
  read exact stored values (0.25 / 0.75) or curve samples at computed
  frames. The wrap slots drive `processNextBuffer` directly with the
  existing jump-test geometry (900 BPM, loop 100-500 / pattern length 192
  ticks) and assert the wrap actually happened (play position back in
  range) before asserting the tail — no timing dependence.
- **At the cause and complete.** The publish itself now walks the same
  containers the per-tick read resolves, in the same order, with the same
  addressing (`patternStoreReadTime` shared by block build and splice).
  Siblings checked: `fillAutomatedValues` (global-first order preserved);
  `processAutomations` mode/container switch mirrored (Pattern gets the
  store and no global; MidiClip gets neither walk; None gets the song
  container the direct test seam uses); `PatternStore::fillAutomatedValues`
  (clipNum-bars offset + clamp mirrored); `gatherAutomationClips`
  (type/mute gate mirrored, `clipNum >= numOfClips` refused);
  `patternNumber()` nullopt parity (cluster 5212); the latency gate/shift,
  Off gate and pre-first prefix (unchanged shared body). The only other
  `publishAutomationRamp` producer, `ModulationLayer.cpp`, is untouched.
  Jump/Seek/RenderLock/Track/Allocation family: 8/8 pass (test-4-family.log).
- **No collateral damage.** No serialization, attribute, registration-list
  (beyond the two source manifests + reason lines) or control-command
  change; no new limit or refusal — the walks only widen *which already
  sample-accurate clips* reach the existing publish, in containers already
  resolved per tick. Projects with no sample-accurate global/pattern clip
  pay only the extra type tests on those tracks and publish nothing, as
  before. `AutomationDocsAgree` passes (test-5-docs.log).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable — verdict
  FIXED on a REAL defect, with the RED/4b evidence above against
  `src/core/Song.cpp:620` (pre-fix publish over the playback list only).
- **Undo.** No journalled state is written by this change (no command, no
  model write outside the existing ramp publish); `ramp_set`'s checkpoint
  behaviour is untouched, and the save/reload slot in the same test file
  still passes in every GREEN run.
- **Round 2 (submit-check ASK items, with evidence).** Fails without / passes
  with: RED test-1-red.log EXIT=8, 4b reverted test-3-reverted.log EXIT=8
  (nested nullptr, wrap frame reads 0.75, surface reports `block`), restored
  test-4-restored.log EXIT=0. Deterministic: direct `buildAutomationRamps` /
  `writeBlockRamp` seams, injected constant curves and tick positions, an
  explicit 900 BPM tempo guard and `incrementPeriodCounter()` — no wall
  clock, sleeps, threads or races. At the cause and complete: (A) nested
  walk mirrors `TrackContainer.cpp:612-614` addressing and the gather's
  span/mute tests, gated to the song container like the global walk, after
  the global pre-walk; siblings `publishPatternStoreRamps`,
  `fillAutomatedValuesSpliced` and the jump splice are untouched and still
  pass (`AutomationRampJumpTest`/`SeekTest` in the 6/6 and 25/25 runs).
  (B) `addRampKnot` has exactly one caller (`writeBlockRamp`, all four knot
  sites pass the length); non-pattern clips keep the old clamp, and a
  missing/zero pattern length keeps the old unreduced read. (C)
  `rampCanServe`'s three callers (ramp_get mode, sample_accurate_count,
  ramp_set before-state) all read the one predicate; no command, schema or
  reversibility row string changed (comment only in the reversibility
  table), so `ControlCommandsSnapshot` still passes (test-7-control.log).
  No collateral damage: no serialization change — a saved
  `sample_accurate="1"` pattern clip's file bytes are identical, it simply
  renders at the precision it always declared; no new limit (pattern length
  guarded > 0, out-of-range pattern index skipped, missing number publishes
  nothing); projects with no nested/sample pattern clips pay only the extra
  track type tests. The 25-test Automation family passes (test-6).
- **Sibling commands (submit-check ASK).** The only consumers of
  `sampleAccurate()`/`rampCanServe` are `clipPublishesRamp`
  (`src/core/Song.cpp:1747`), `rampCanServe` itself and its three callers in
  `ControlCommandsAutomationRamp.cpp` (`ramp_get`'s mode, its
  `sample_accurate_count`, `ramp_set`'s before-state) — verified by searching
  `sampleAccurate()` across the tree this session. Of the listed siblings,
  `automation.ramp_get` and `automation.ramp_set` are the two in the changed
  file and are consistent by construction (one shared predicate, rewritten
  test above); `automation.add_point`, `add_trim`, `clear`, `draw_shape`,
  `move_point` (curve edits), `get_state`, `last_touched` (reads),
  `lane_add`, `lanes_set_collapsed` (lane structure), `editor_mode`,
  `mode_set`, `record_mode_set` (mode/record state) and
  `latency_compensation` (the snapshot gate inside `clipPublishesRamp`,
  unchanged) live in the other automation command files, read neither
  predicate, and are unaffected — a point written by `add_point` onto a
  pattern clip simply renders through the same `writeBlockRamp` as any
  clip's, which is the intended contract. Their tests are in the passing
  25-test Automation family (test-6) and `ControlAutomationScriptTest` /
  `ControlAutomationModesTest` (test-7-control.log).
- **Realtime.** The added walks iterate existing vectors by reference, take
  each publishing clip's existing try-lock once, and copy the fixed-capacity
  ramp — no allocation, free, lock-wait or log on the audio thread.
  `SampleAccurateAutomationTest::theSampleAccuratePathAllocatesNothing`
  (64 blocks, 0 allocations) passes in the family run, now with the global
  walk included in the measured entry. Local TSan does not run on this box;
  no new shared state is introduced (pattern/global tracks are read exactly
  as the per-tick pass already reads them).
- **GUI.** No file under `src/gui/` changed and no GUI entry point is
  affected, so no screenshot/state-sequence GUI artifact is claimed; the
  proof manifest's `state-sequence` artifact records the transport states
  the pattern slot drove (required for a `src/core/Song.cpp` change).
- **Registration.** New file `AutomationPreFirstValueTestParts1.h` added to
  `tests/fork-sources.txt` and `tests/all-sources.txt` (the latter's
  `git ls-files` recipe derives it once staged); inherited
  `src/core/Song.cpp` and `include/Song.h` got reason lines in
  `tests/upstream-modifications.txt`; all end with a newline. The split was
  required by Gate 7 (feature-check-1.log): growing the host test file past
  500 code lines was a new regression, and re-anchoring the baseline was
  not an option — the Parts split (the repo's established pattern) fixes it
  without touching any gate. Final feature_check (feature-check-3.log):
  all 8 rows PASS, complexity/file-length "no new item in your files".
- **Portability.** Standard C++20 + Qt5/6-common API only
  (`std::optional` via `patternNumber()`, `dynamic_cast`, `std::ceil`):
  no Qt-6-only call, no `std::filesystem`, no POSIX headers. Reviewed for
  Windows/MSVC and Qt 5; not built there in this session.

## Other findings

- (Closed in round 2) the former findings here — the stale pattern-precision
  docs sentence and the unpublished song-nested `PatternClip` ramp — are
  fixed above; the docs and the gate's pinned phrases moved together.
- (Closed in round 3) the former known remaining limit in
  `docs/SAMPLE-ACCURATE-AUTOMATION.md` item 2 — a mid-block transport jump
  holding a song-nested pattern clip's ramp — is fixed by forwarding the splice
  to the nested PatternStore read, with regression
  `aSongNestedPatternClipFollowsALoopWrapAtSamplePrecision`. The wrapped
  pre-first value sharing is fixed by the per-knot pre-first mask, with
  regression `aPatternWrapKeepsEachTargetsOwnPreFirstValue`.
- `ControlReversibilityTranscript` fails in this environment for an
  unrelated reason, seen twice (test-7-control.log, test-8-rerun):
  "section E could not run: plugin.list offered no 'amplifier' device" —
  the transcript's own log shows `plugin.list` offering only the builtin
  Delay effect. No plugin code is touched by this change; the amplifier
  device is absent from this build. `ControlCommandsSnapshot` passes in the
  same run.
