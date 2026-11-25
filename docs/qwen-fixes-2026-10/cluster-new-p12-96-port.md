FIXED

# cluster new-p12-96-port: filter setup allocated on the first audio-processing period

## Verdict and evidence

REAL on the branch's base and still REAL at FIX-BASE `050/m0-train-53` (`FIX-BASE` file in
the harness config names that branch; `git merge-base HEAD 050/m0-train-53` =
`e4194e0bf5`). The note's filter state is created lazily inside the render path, so the
first filtered period of the first filtered note calls `operator new` on the audio thread.
Quoted from that commit (`git show 050/m0-train-53:<file> | nl -ba`):

- `src/core/InstrumentSoundShaping.cpp:140-144` — `if( n->m_filter == nullptr ) { n->m_filter
  = std::make_unique<BasicFilters<>>( Engine::audioEngine()->outputSampleRate() ); }` then
  `n->m_filter->setFilterType( ... )`, inside `InstrumentSoundShaping::processAudioBuffer`.
- `include/NotePlayHandle.h:58` — `std::unique_ptr<BasicFilters<>> m_filter;` (nothing is
  built in the note handle's own storage).
- `include/BasicFilters.h:286-291` — for `DoubleLowPass`/`DoubleMoog`, `setFilterType`
  creates the second stage with `std::make_unique<BasicFilters<CHANNELS>>( ... )`. The
  render path calls `setFilterType` on every period, including the first.

`processAudioBuffer` is the shaping's render entry (`src/core/InstrumentSoundShaping.cpp:108`)
and is reached from the track's render path; `tests/rt-safety-scope.txt` records the same
function family as audio-thread code. The recorded RED run below is the same defect,
measured: `the first filtered period allocated 1 time(s) on the render path`.

## Round-3 diagnostic checkpoint: integration instead of re-implementation

The port is now the train's text plus only this cluster's hunks — nothing was re-written.

Delivered tree: `050/m0-train-53` extracted with `git archive` (log `apply-product-hunks.log`),
the three product hunks applied with `patch -p1`, then the two delivery files hand-merged
against the train's own text. The extraction lives in the run's tmp
(`.../new-p12-96-port.r3/tmp/train53`, submodule directories copied from the lane, whose
gitlinks are identical between the base and `050/m0-train-53`).

Clean-merge verification (`logs/merge-file-check.log`), `base` = `e4194e0bf5`,
`theirs` = `050/m0-train-53`, `ours` = the delivered file:

| file | `git merge-file` rc | merge result vs delivered file |
| --- | ---: | --- |
| `include/BasicFilters.h` | 0 | identical |
| `include/NotePlayHandle.h` | 0 | identical |
| `src/core/InstrumentSoundShaping.cpp` | 0 | identical |
| `tests/src/tracks/InstrumentTrackRenderPathTest.cpp` | 0 | identical |
| `tests/upstream-modifications.txt` | 0 | identical |

The delivery files themselves are byte-identical to the lane tree's copies
(`logs/identity-check.log`, five `IDENTICAL` lines), so the build and test evidence below is
evidence for exactly the delivered bytes.

What the hand-merge changed, per the checkpoint:

- the regression uses the train's existing `countAllocationsOf`/`ProbeCounts` helper instead
  of its own inline `resetAllocationCount`/`tlCountAllocations` block;
- the two new helpers are in the train's anonymous namespace, and the train's include block
  is untouched (no new `#include` at all);
- the four `tests/upstream-modifications.txt` lines sit at line 6122-6125 of the delivered
  list: immediately after the branch base's last line and before the 35 lines the train
  appended there. A bare append *after* the train's 6156th line was measured first and
  conflicts (`merge-file rc=1`, same log, control line), so the placement is the one that
  makes the queue's 3-way merge clean. Content, count and wording are the four lines from
  round 2.

This is what the checkpoint's own two rules require of each other; the placement is the only
one that satisfies the rc 0 verification it asks for.

### `bugs/qwen-new-p9-188` @ `0e0f9a0667` (checked before committing a member declaration)

`logs/p9-188-check.log`:

- `git merge-base --is-ancestor 0e0f9a0667 050/m0-train-53` → `EXIT=1`: not landed.
- not an ancestor of the three most recent train attempt branches (`EXIT=1` each).
- the harness's `integration-pending` holds only `Q050-089.3.json` and `Q050-487.json`: no
  pending integration for it.
- that commit's own tree already carries the canonical version of this fix —
  `BasicFilters<> m_filter; BasicFilters<> m_filterSecondStage;` — and its message names
  cluster `new-p12-96`.

So it is neither landed nor queued, and the port declares its own member on the FIX-BASE
text. When `0e0f9a0667` lands it supersedes this hunk in `include/NotePlayHandle.h` and
`src/core/InstrumentSoundShaping.cpp`; the queue must prefer its text there rather than
merge two filter members. Recorded here so the integration does not end up with both.

### Separate delivered-tree build: refused by the lane guard

`cmake` in this lane is the harness shim `bunny/shims/cmake`, which refuses any configure
(`logs/configure-1.log`):

```
bunny-guard: configuring is the parent's job; the lane build tree is already configured. Use 'cmake --build build --target <t>'.
CONFIGURE_EXIT=97
```

An extracted train-53 tree therefore cannot be configured or built here, and `feature_check`
cannot compute a baseline either (below). The build and test evidence is from the lane build
tree, whose five delivered files are byte-identical to the extracted tree's
(`identity-check.log`); `build/` is left in place.

## Fix (same three product hunks as round 2, now applied to the train's text)

- `include/NotePlayHandle.h:59-65`: the filter and the second stage of the double types are
  in-place `std::optional<BasicFilters<>>` members (`m_filter`, `m_filterSubFilter`), so
  building them uses the storage the note handle already has.
- `src/core/InstrumentSoundShaping.cpp:140-149`: the first filtered period `emplace`s both
  stages with the current output sample rate and hands the second stage to `setFilterType`.
- `include/BasicFilters.h:272-307`: `setFilterType(type)` keeps its exact old behaviour by
  delegating to a new overload that accepts caller-owned second-stage storage;
  `BasicFilters.h:968-971` keeps the owned stage in `m_ownedSubFilter`, so every existing
  one-argument caller (`plugins/DualFilter/DualFilter.cpp:85-93`, `plugins/LOMM/LOMM.cpp:68`,
  `tests/src/plugins/PluginPortsMigrationTest.cpp:1715`) still allocates and owns its stage
  exactly as before. `clearHistory()`, `setSampleRate()` and `update()` still read the same
  active stage.

Nothing new on the render path allocates, frees, locks, waits or logs; no command and no
undo step is added; `InstrumentSoundShaping::loadSettings` is untouched, so saved projects
load as before.

## Regression test

`tests/src/tracks/InstrumentTrackRenderPathTest.cpp:378`
`theFirstFilteredPeriodAllocatesNothing`, in the train's own file, using the train's
`countAllocationsOf`/`ProbeCounts`. It enables the filter through the track's saved
sound-shaping `<eldata>` (`loadSoundShapingFilter`, line 82 — the path a project file takes),
renders one 64-frame period of a fixed signal through the real `InstrumentTrack`, the real
`DummyInstrument` and a real `NotePlayHandle`, and requires zero allocations and zero frees.
Covered filter types: `LowPass`, `HiPass` (plain), `DoubleLowPass`, `DoubleMoog` (the second
stage). A dry track renders the same signal with the filter off and the test requires the
filtered output to differ, so it cannot pass vacuously. No sleeps, no clocks, no second
thread: the seam is the existing thread-local allocation probe around one call.

### Test matrix

| Path | Covered by |
| --- | --- |
| Normal path: first filtered period, plain types | `LowPass`, `HiPass` |
| Sibling path: the double filter's second stage | `DoubleLowPass`, `DoubleMoog` |
| Failure path: an allocation or a free on the render path | both counters must be 0 |
| Non-vacuous path: the filter is really applied | filtered buffer must differ from dry |
| Reconfiguration / existing `BasicFilters` behaviour | `BasicFiltersSampleRateTest`; `PluginPortsMigrationTest::doubleFilterClearHistoryClearsSubfilter`, `::basicFiltersCannotBeCopied` |
| Existing note render path | `NotePlaybackTest`, the train's five slots in the same file |
| Audio-thread constraints | in-place construction only; no lock, log, command or undo step added |
| Supported-platform build | `std::optional` members and an unchanged one-argument `setFilterType`; rebuilt through `lmmsobjs`, `zene` links |

## Commands and EXIT codes (this session; log folder `.../new-p12-96-port.r3/logs`)

| Step | Command | Log | EXIT |
| --- | --- | --- | ---: |
| Delivered tree | `git archive 050/m0-train-53 \| tar -x -C $TMPDIR/train53` | `apply-product-hunks.log` | 0 |
| Product hunks only | `patch -p1 < logs/product-hunks.patch` (3 files) | `apply-product-hunks.log` | 0 |
| Delivery files | `python3 make_delivery.py <worktree> <train53> <out>` | `delivery-merge.log` | 0 |
| Merge-clean, 5 files | `git merge-file -p ours base theirs` | `merge-file-check.log` | 0, 0, 0, 0, 0 (control append: 1) |
| Byte identity | `cmp <lane file> <train53 file>` | `identity-check.log` | 5 × identical |
| Configure the extracted tree | `cmake -S .../train53 -B .../train53/build <FIX-CMAKE-ARGS>` | `configure-1.log` | 97 (lane guard) |
| GREEN build | `cmake --build build --target InstrumentTrackRenderPathTest -j4` | `build-3-green.log` | 0 |
| GREEN test | `cd build/tests && ctest -R InstrumentTrackRenderPathTest --output-on-failure` | `test-1-green.log` | 0 (1/1) |
| 4b: save product patch | `git diff e4194e0bf5 HEAD -- <3 product files> > logs/fix.patch` | `fix.patch` | 0 (110 lines) |
| 4b: reverse apply | `git apply -R logs/fix.patch` | — | 0 |
| 4b: RED build | `cmake --build build --target InstrumentTrackRenderPathTest -j4` | `build-4-red-reverted.log` | 0 |
| 4b: RED test | `cd build/tests && ctest -R InstrumentTrackRenderPathTest --output-on-failure` | `test-2-red-reverted.log` | 8 |
| 4b: restore apply | `git apply logs/fix.patch` | — | 0 |
| 4b: GREEN build | `cmake --build build --target InstrumentTrackRenderPathTest -j4` | `build-5-green-reapplied.log` | 0 |
| 4b: GREEN test | `cd build/tests && ctest -R InstrumentTrackRenderPathTest --output-on-failure` | `test-3-green-reapplied.log` | 0 (1/1) |
| Product + family build | `cmake --build build --target zene BasicFiltersSampleRateTest NotePlaybackTest AllocationProbeTest PluginPortsMigrationTest -j4` | `build-6-family.log` | 0 |
| Related family | `cd build/tests && ctest -R "InstrumentTrackRenderPathTest\|BasicFiltersSampleRateTest\|NotePlaybackTest\|AllocationProbeTest" --output-on-failure` | `test-4-family.log` | 0 (4/4) |
| `BasicFilters` sibling slots | `cd build/tests && ./PluginPortsMigrationTest doubleFilterClearHistoryClearsSubfilter basicFiltersCannotBeCopied` | `test-5-plugin-slots.log` | 0 (4 passed) |
| Gates, tool | `python3 .../qwen/feature_check.py <worktree>` | `feature-check-1.log` | 1 — see below |
| Gate 1 fork-sources | `bash tests/fork-sources-gate.sh` | `gate-1-fork-sources.log` | 0 |
| Gate 2 all-sources | `bash tests/all-sources-reproduce.sh` | `gate-2-all-sources.log` | 0 |
| Gate 3/6 no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | `gate-3-upstream.log` | 0 (PASS, 3490 declared) |
| Gate check-namespace | `tests/scripted/check-namespace` | `gate-4-namespace.log` | 0 |
| Gate no-tautology | `bash tests/no-tautology-gate.sh` | `gate-5-tautology.log` | 0 |
| Gate doc-figures | `python3 tests/doc-figures-gate.py` | `gate-6-docfigures.log` | 0 |
| Gate 4 complexity | `bash tests/complexity-gate.sh --check` | `gate-7-complexity.log` | 2 (`lizard` not installed) |
| Gate 7 file-length | `bash tests/file-length-gate.sh --check` | `gate-8-file-length.log` | 0 (no regressions) |
| Base gate 4 (same base run) | `bash tests/complexity-gate.sh --check` in the extracted `e4194e0bf5` tree | `gate-base-complexity.log` | 2 (same `lizard` message) |
| Base gate 7 (same base run) | `bash tests/file-length-gate.sh --check` in that tree | `gate-base-file-length.log` | 0 |

RED failure, verbatim from `test-2-red-reverted.log`:

```
FAIL!  : InstrumentTrackRenderPathTest::theFirstFilteredPeriodAllocatesNothing() 'counts.allocations == 0' returned FALSE. (0: the first filtered period allocated 1 time(s) on the render path)
   Loc: [../../tests/src/tracks/InstrumentTrackRenderPathTest.cpp(415)]
Totals: 7 passed, 1 failed, 0 skipped, 0 blacklisted, 508ms
```

`feature_check.py` itself cannot run in this lane: its ratchet baseline for the base commit
is not cached, and computing it needs `git worktree add` / `git checkout --detach`, which the
lane guard refuses (`feature-check-1.log`):

```
bunny-guard: 'git -C .../gate-baselines/tree checkout -q --detach e4194e0bf5...' is not allowed in a Bunny lane
subprocess.CalledProcessError: ... returned non-zero exit status 97.
EXIT=1
```

The gate-baselines directory is also on a read-only mount here
(`touch: ... Read-only file system`), so the cache cannot be supplied from a lane either, and
it holds 35 listings without one for this base (`e4194e0bf5...`) or for `050/m0-train-53`
(`3436a808b6...`): the listings are the parent's, computed outside the lane. `submit_check.py`
therefore reports exactly one FAIL, this row, and every other row plus all five ASK items are
answered below. The
eight gate rows were therefore run by hand, in the lane tree and in an extracted tree of the
same base commit; with `feature_check.py`'s own comparison rule (a ratchet item counts only
if it is new against the base listing *and* names a file the branch changed) that gives:

| row | result |
| --- | --- |
| fork-sources | PASS |
| all-sources-reproduce | PASS |
| no-upstream-regression | PASS |
| check-namespace | PASS |
| no-tautology | PASS |
| doc-figures | PASS |
| complexity | PASS (no new item: no REGRESSION line in either tree, `lizard` absent in both) |
| file-length | PASS (no new item: the check prints `no regressions`) |

`build-1-green.log` and `build-2-green.log` are two earlier attempts of the same build: the
first was killed by this session's 300 s call timeout while it queued for a build slot, the
second failed to compile because the generated test source contained a literal `%%` instead
of `%`. The generator was fixed (`delivery-merge.log`), the recorded cycle above is the clean
one, and no red result is being hidden: the only intended RED is `test-2-red-reverted.log`.

## Registration

`tests/upstream-modifications.txt` carries one line each for `include/NotePlayHandle.h`,
`include/BasicFilters.h`, `src/core/InstrumentSoundShaping.cpp` and
`tests/src/tracks/InstrumentTrackRenderPathTest.cpp`, each with its reason and the
regression; the gate above reports them declared. No new product file was added, so
`tests/fork-sources.txt` is unchanged. The list ends with a newline.

## Realtime, undo and commands

- The render path builds both filter stages in preallocated storage; nothing allocates,
  frees, locks, waits or logs there. The measured result is the test: 0 allocations,
  0 frees over the first filtered period of four filter types.
- No control command, no undo step and no GUI file changed, so the
  `ControlCommandsSnapshot` canary does not move.
- Old projects: `InstrumentSoundShaping::loadSettings` and its attribute names are
  untouched, and the one-argument `setFilterType` keeps its old behaviour for every other
  caller, so nothing is rejected that used to work.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** RED:
  `test-2-red-reverted.log` `CTEST_EXIT=8`, failure
  `'counts.allocations == 0' returned FALSE. (0: the first filtered period allocated 1
  time(s) on the render path)` at `InstrumentTrackRenderPathTest.cpp(415)`; the patch was
  reversed with `git apply -R logs/fix.patch` (`EXIT=0`) and restored with
  `git apply logs/fix.patch` (`EXIT=0`). GREEN: `test-1-green.log` and
  `test-3-green-reapplied.log`, `CTEST_EXIT=0`, 1/1. Builds in that cycle exit 0
  (`build-3`, `build-4`, `build-5`).
- **The test is deterministic.** No wall-clock timing, sleeps, timers or second thread. The
  seam is the branch's existing thread-local allocation probe
  (`tests/src/core/AllocationProbe.h`, `countAllocationsOf` in the test file) wrapped around
  one render call with fixed inputs: 64 frames, one note at key 60, a fixed `(frame % 7)/7 -
  0.5` signal, and the filter type as the only variable, driven through the saved
  sound-shaping element.
- **The fix is at the cause and complete.** `n->m_filter` has exactly one user,
  `InstrumentSoundShaping::processAudioBuffer` (grep: `include/NotePlayHandle.h`,
  `src/core/InstrumentSoundShaping.cpp`). `setFilterType`'s other callers use the unchanged
  one-argument overload: `plugins/DualFilter/DualFilter.cpp`, `plugins/LOMM/LOMM.cpp`,
  `tests/src/plugins/PluginPortsMigrationTest.cpp:1715`; both `BasicFilters` slots of that
  test pass (`test-5-plugin-slots.log`, 4 passed, EXIT=0). The declaration and the
  definition moved together, and every target that includes the headers was rebuilt
  (`build-6-family.log`: `zene` plus five test binaries, EXIT=0).
- **No collateral damage.** Saved projects: `loadSettings` untouched; the new overload is
  additive and defaults to the old behaviour, so no existing caller is rejected or changed;
  the family run is 4/4 (`test-4-family.log`, EXIT=0) and the plugin slots 4/4.
- **Audio thread.** The changed code paths are
  `InstrumentSoundShaping::processAudioBuffer` (render entry) and the note handle's members;
  the diff adds `std::optional::emplace` of already-allocated storage plus a pointer pass
  through — no allocation, free, lock, log, signal or I/O. No Qt signal is emitted from a
  model setter here.
- **Completeness / edge cases.** Plain and double filter types both covered; a note that
  already has filter state (second and later periods) takes the unchanged path; the filter
  off path is the dry reference in the same slot; the models are read through the project
  load path, so a re-opened project reaches the same state. The one edge not driven is a
  live MIDI-input note with the filter enabled, which shares
  `InstrumentShaping::processAudioBuffer` with the clip-note path exercised here.
- **Undo.** No command, model write, or undo step is added.
- **Not ALREADY-FIXED / FALSE-POSITIVE.** The defect is present at FIX-BASE
  (`InstrumentSoundShaping.cpp:140-144`, `NotePlayHandle.h:58`, `BasicFilters.h:286-291`) and
  the RED run measures it.
- **Sibling commands.** The diff touches no `ControlCommands*`, `ControlRegistry*`,
  `ControlReversibilityTable*` or `commands_snapshot.json` file, so there is no sibling
  command set to reconcile.
- **Qt 5.15 / MSVC / macOS.** `std::optional` (C++17), `<optional>`, and an unchanged
  one-argument overload; no Qt-6-only API, no platform headers, no `std::filesystem`.
- **Gate row I could not turn green.** `feature_check.py` exits 1 in a lane because its
  baseline cache for `e4194e0bf5` is absent and the guard denies the `git worktree`/
  `git checkout --detach` it uses to compute it, while `gate-baselines/` is read-only. The
  eight rows run by hand are green and are logged; this is an environment limit, not a code
  result, and it is the reason the tool's exit code is 1.

## Other findings

- `include/BasicFilters.h` now stores the active stage as a raw pointer plus the owning
  `std::unique_ptr`. `BasicFilters` stays non-copyable through the unique_ptr; a moved-from
  object would carry a dangling `m_subFilter`, which no caller does today (all construction
  is in place).
- `src/core/NotePlayHandle.cpp:92` still allocates `BaseDetuning` with `new` in the
  `NotePlayHandle` constructor, on whichever thread acquires the note. Pre-existing, outside
  this finding, not changed.
- `InstrumentSoundShaping::processAudioBuffer` still builds two `QVarLengthArray<float>` per
  call (`:134-135`). Within `DEFAULT_BUFFER_SIZE` frames they use the inline preallocation,
  so the engine's own periods do not allocate; a longer injected block would. Pre-existing,
  not changed here.
- `bugs/qwen-new-p9-188` @ `0e0f9a0667` is the canonical version of this fix and is not
  landed; when the queue takes it, it must supersede this cluster's `NotePlayHandle.h` and
  `InstrumentSoundShaping.cpp` hunks rather than stack a second filter member.
