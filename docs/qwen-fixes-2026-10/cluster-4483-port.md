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
     splice request, so it still gets no tail (and no block ramp).

Realtime: nothing is built and nothing allocates — the added walks iterate
existing track vectors by reference (`forEachRampClipInTrack`,
`src/core/Song.cpp:1752`; `track->numOfClips()` guards the pattern clip
index), and the per-clip body keeps its fixed-capacity stack `AutomationRamp`
and its single `RenderLock` try-lock. The null guard in
`isPlayingAutomationTrack` is the only other behavioural touch.

Deliberately not changed: a `PatternClip` occurrence nested in a song
(Song-mode playback) still gets no ramp — it has no single block timeline
(the pattern loops modulo its length inside the song clip), which is the
documented limitation behind `automation.ramp_set`'s pattern refusal
(`docs/SAMPLE-ACCURATE-AUTOMATION.md` item 2, `rampCanServe` at
`src/core/ControlCommandsAutomationRamp.cpp:106-109`). The finding's pattern
half is Pattern *playback*, whose timeline is the pattern loop itself.
`automation.ramp_set`/`ramp_get` are unchanged (as in the original 4483 fix),
as is MidiClip playback (no global walk, matching `processAutomations`).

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

## Self-check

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

- `docs/SAMPLE-ACCURATE-AUTOMATION.md` item 2 still says a pattern clip
  "always renders at block precision". Since the original 4483 fix (and
  this port) Pattern *playback* publishes its ramp; the sentence remains
  true for song-nested pattern playback and for the `ramp_set` refusal
  contract, which `tests/automation-docs-agree.py` pins verbatim. Rewording
  the docs to qualify Pattern playback is a separate docs change, not done
  here so the pinned gate wording does not move in a bug-fix commit.
- Song-mode nested `PatternClip` occurrences still publish no ramp (see
  "Deliberately not changed"). If that path is ever to be sample-accurate
  it needs its own block-timeline design (modulo pattern loop inside a
  song clip); it is out of this finding's scope, as it was in the original.
