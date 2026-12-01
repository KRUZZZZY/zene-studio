FIXED

# cluster new-p12-96-port: filter setup allocated on the first audio-processing period

## Verdict and evidence

REAL. The note's filter state is created lazily inside the render path, so the first filtered
period of the first filtered note calls `operator new` on the audio thread. The branch base
(`git merge-base HEAD 050/m0-train-54` = `e4194e0bf5`) and the current FIX-BASE
`050/m0-train-54` both carry the defect; quoted from that commit
(`git show 050/m0-train-54:<file> | nl -ba`):

- `src/core/InstrumentSoundShaping.cpp:140-144` — `if( n->m_filter == nullptr ) { n->m_filter
  = std::make_unique<BasicFilters<>>( Engine::audioEngine()->outputSampleRate() ); }` and then
  `setFilterType( ... )` on every period, inside
  `InstrumentSoundShaping::processAudioBuffer` (`:108`, the shaping's render entry; the same
  function family is listed as audio-thread code in `tests/rt-safety-scope.txt`).
- `include/NotePlayHandle.h:58` — `std::unique_ptr<BasicFilters<>> m_filter;`.
- `include/BasicFilters.h:286-291` — for `DoubleLowPass`/`DoubleMoog`, `setFilterType` creates
  the second stage with `std::make_unique<BasicFilters<CHANNELS>>( ... )`.

Measured, not inferred: the RED run below reports `the first filtered period allocated 1
time(s) on the render path`.

## Integration on the train's text (delivery = the train plus this cluster's hunks)

Nothing is re-implemented. The delivered tree is `050/m0-train-54` extracted with
`git archive` (`logs/apply-product-hunks.log`, submodule directories copied from the lane —
their gitlinks are identical between the base and the train), the three accepted product hunks
applied with `patch -p1`, and the two delivery files hand-merged against the train's own text.

Between `050/m0-train-53` and `050/m0-train-54` exactly one of my five files moved:
`tests/upstream-modifications.txt` (6156 → 6191 lines). The three product files and
`tests/src/tracks/InstrumentTrackRenderPathTest.cpp` are byte-identical in both, so the
product change and the regression slot are unchanged; only the registration list was
re-merged against the newer text.

`git merge-file` clean-merge check, `logs/merge-file-check.log` (`base` = `e4194e0bf5`,
`theirs` = `050/m0-train-54`, `ours` = the delivered file):

| file | `git merge-file` rc | merge result vs delivered file |
| --- | ---: | --- |
| `include/BasicFilters.h` | 0 | identical |
| `include/NotePlayHandle.h` | 0 | identical |
| `src/core/InstrumentSoundShaping.cpp` | 0 | identical |
| `tests/src/tracks/InstrumentTrackRenderPathTest.cpp` | 0 | identical |
| `tests/upstream-modifications.txt` | 0 | identical |

The five delivered files are byte-identical to the extracted tree's copies
(`logs/identity-check.log`, five `IDENTICAL` lines), so the build and test evidence below is
evidence for exactly the delivered bytes.

Per the checkpoint, in the delivered test file:

- the regression uses the train's existing `countAllocationsOf`/`ProbeCounts` helper
  (`InstrumentTrackRenderPathTest.cpp:218-230`) instead of its own inline
  `resetAllocationCount`/`tlCountAllocations` block;
- the two new helpers are in the train's anonymous namespace (`:82` and `:96`), and the
  train's include block is untouched — the diff adds no `#include` at all;
- the four `tests/upstream-modifications.txt` lines are at 6122-6125 of the delivered list:
  directly after the branch base's last line and before the 70 lines the train appended
  there. A bare append *after* the train's 6191st line was measured first and conflicts
  (`merge-file rc=1`, control line of the same log), so this is the placement that makes the
  queue's 3-way merge clean. Content, count and wording are the four lines from round 2.

### `bugs/qwen-new-p9-188` @ `0e0f9a0667` (re-checked before keeping the member declaration)

`logs/p9-188-check.log`, this session:

- `git merge-base --is-ancestor 0e0f9a0667 050/m0-train-54` → `EXIT=1`; against
  `050/m0-train-53` → `EXIT=1`: not landed.
- the harness's `integration-pending` holds only `Q050-089.3.json` and `Q050-487.json`: no
  pending integration for it.
- that commit's own tree already carries the canonical member
  (`BasicFilters<> m_filter; BasicFilters<> m_filterSecondStage;`) and its message names
  cluster `new-p12-96`.

So it is neither landed nor queued, and this port declares its own member on the FIX-BASE
text. When `0e0f9a0667` lands it supersedes this cluster's `include/NotePlayHandle.h` and
`src/core/InstrumentSoundShaping.cpp` hunks; the queue must prefer its text there rather than
end up with two filter members. Recorded so the integration does not stack both.

### A separately configured build of the extracted tree is refused by the lane guard

`cmake` in a lane is the harness shim, which refuses any configure; re-checked this session
(`logs/configure-1.log`):

```
bunny-guard: configuring is the parent's job; the lane build tree is already configured. Use 'cmake --build build --target <t>'.
CONFIGURE_EXIT=97
```

The build and test evidence is therefore from the lane build tree, whose five delivered files
are byte-identical to the extracted tree's (`identity-check.log`); `build/` is left in place.

## Fix (three product hunks, applied to the train's text)

- `include/NotePlayHandle.h:59-65`: the filter and the second stage of the double types are
  in-place `std::optional<BasicFilters<>>` members (`m_filter`, `m_filterSubFilter`), so
  building them uses storage the note handle already has.
- `src/core/InstrumentSoundShaping.cpp:140-149`: the first filtered period `emplace`s both
  stages with the current output sample rate and hands the second stage to `setFilterType`.
- `include/BasicFilters.h:272-307`: `setFilterType(type)` keeps its exact old behaviour by
  delegating to a new overload that accepts caller-owned second-stage storage;
  `BasicFilters.h:968-971` keeps the owned stage in `m_ownedSubFilter`, so every existing
  one-argument caller — `plugins/DualFilter/DualFilter.cpp:85-93`, `plugins/LOMM/LOMM.cpp:68`,
  `tests/src/plugins/PluginPortsMigrationTest.cpp:1715` — still allocates and owns its stage
  exactly as before. `clearHistory()`, `setSampleRate()` and `update()` still read the same
  active stage.

Nothing added on the render path allocates, frees, locks, waits or logs; no command and no
undo step is added; `InstrumentSoundShaping::loadSettings` is untouched, so saved projects
load as before.

## Regression test

`tests/src/tracks/InstrumentTrackRenderPathTest.cpp:378`
`theFirstFilteredPeriodAllocatesNothing`, in the train's own file, using the train's
`countAllocationsOf`/`ProbeCounts`. It enables the filter through the track's saved
sound-shaping `<eldata>` (`loadSoundShapingFilter`, `:82` — the path a project file takes),
renders one 64-frame period of a fixed signal through the real `InstrumentTrack`, the real
`DummyInstrument` and a real `NotePlayHandle`, and requires zero allocations and zero frees.
Types covered: `LowPass`, `HiPass` (plain) and `DoubleLowPass`, `DoubleMoog` (the second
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
| Existing note render path | `NotePlaybackTest`; the train's five slots in the same file |
| Audio-thread constraints | in-place construction only; no lock, log, command or undo step added |
| Supported-platform build | `std::optional` members and an unchanged one-argument `setFilterType`; rebuilt through `lmmsobjs`, `zene` links |

## Commands and EXIT codes (this session; logs in `.../new-p12-96-port.r4/logs`)

| Step | Command | Log | EXIT |
| --- | --- | --- | ---: |
| Delivered tree | `git archive 050/m0-train-54 \| tar -x -C $TMPDIR/train54` | `apply-product-hunks.log` | 0 |
| Product hunks only | `patch -p1 < logs/product-hunks.patch` (3 files) | `apply-product-hunks.log` | 0 |
| Delivery files | `python3 make_delivery.py <worktree> <pristine-train-54> <out>` | `delivery-merge.log` | 0 |
| Merge-clean, 5 files | `git merge-file -p ours base theirs` | `merge-file-check.log` | 0, 0, 0, 0, 0 (control bare append: 1) |
| Byte identity | `cmp <lane file> <train54 file>` | `identity-check.log` | 5 × identical |
| Configure the extracted tree | `cmake -S .../train54 -B .../train54/build` | `configure-1.log` | 97 (lane guard) |
| GREEN build | `cmake --build build --target InstrumentTrackRenderPathTest -j4` | `build-1-green.log` | 0 |
| GREEN test | `cd build/tests && ctest -R InstrumentTrackRenderPathTest --output-on-failure` | `test-1-green.log` | 0 (1/1) |
| 4b: save product patch | `git diff e4194e0bf5 HEAD -- <3 product files> > logs/fix.patch` | `fix.patch` | 0 (110 lines) |
| 4b: reverse apply | `git apply -R logs/fix.patch` | — | 0 |
| 4b: RED build | `cmake --build build --target InstrumentTrackRenderPathTest -j4` | `build-2-red-reverted.log` | 0 |
| 4b: RED test | `cd build/tests && ctest -R InstrumentTrackRenderPathTest --output-on-failure` | `test-2-red-reverted.log` | 8 |
| 4b: restore apply | `git apply logs/fix.patch` | — | 0 |
| 4b: GREEN build | `cmake --build build --target InstrumentTrackRenderPathTest -j4` | `build-3-green-reapplied.log` | 0 |
| 4b: GREEN test | `cd build/tests && ctest -R InstrumentTrackRenderPathTest --output-on-failure` | `test-3-green-reapplied.log` | 0 (1/1) |
| Product + family build | `cmake --build build --target zene BasicFiltersSampleRateTest NotePlaybackTest AllocationProbeTest PluginPortsMigrationTest -j4` | `build-4-family.log` | 0 |
| Related family | `cd build/tests && ctest -R "InstrumentTrackRenderPathTest\|BasicFiltersSampleRateTest\|NotePlaybackTest\|AllocationProbeTest" --output-on-failure` | `test-4-family.log` | 0 (4/4) |
| `BasicFilters` sibling slots | `cd build/tests && ./PluginPortsMigrationTest doubleFilterClearHistoryClearsSubfilter basicFiltersCannotBeCopied` | `test-5-plugin-slots.log` | 0 (4 passed) |
| Gates | `python3 .../qwen/feature_check.py <worktree>` | `feature-check-1.log` | 0 (`RESULT: PASS`, 8/8 rows) |

RED failure, verbatim from `test-2-red-reverted.log`:

```
FAIL!  : InstrumentTrackRenderPathTest::theFirstFilteredPeriodAllocatesNothing() 'counts.allocations == 0' returned FALSE. (0: the first filtered period allocated 1 time(s) on the render path)
   Loc: [../../tests/src/tracks/InstrumentTrackRenderPathTest.cpp(415)]
Totals: 7 passed, 1 failed, 0 skipped, 0 blacklisted, 508ms
```

The gate table, verbatim from `feature-check-1.log`:

```
feature-check kads-new-p12-96-port (base e4194e0bf, 7 changed files)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

Round 3's single failing pre-submit row was this one: with FIX-BASE on `050/m0-train-53` the
tool had no ratchet baseline cached for the base commit, tried to compute one with
`git worktree add` / `git checkout --detach` (which the lane guard refuses), and exited 1.
The harness has since cached the base listing
(`gate-baselines/e4194e0bf5….json`) and the tool now runs and passes here unchanged.

## Registration

`tests/upstream-modifications.txt` carries one line each for `include/NotePlayHandle.h`,
`include/BasicFilters.h`, `src/core/InstrumentSoundShaping.cpp` and
`tests/src/tracks/InstrumentTrackRenderPathTest.cpp`, each with its reason and the regression
name; `no-upstream-regression` classifies them as declared divergences (gate output above).
No new product file was added, so `tests/fork-sources.txt` is unchanged. The list ends with a
newline.

## Realtime, undo and commands

- The render path builds both filter stages in preallocated storage; nothing allocates, frees,
  locks, waits or logs there. The test is the measurement: 0 allocations and 0 frees over the
  first filtered period of four filter types.
- No control command, no undo step and no GUI file changed, so the `ControlCommandsSnapshot`
  canary does not move.
- Old projects: `InstrumentSoundShaping::loadSettings` and its attribute names are untouched,
  and the one-argument `setFilterType` keeps its old behaviour for every other caller, so no
  existing caller is rejected or changed.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** RED:
  `test-2-red-reverted.log` `CTEST_EXIT=8`, failing on
  `'counts.allocations == 0' returned FALSE. (0: the first filtered period allocated 1 time(s)
  on the render path)` at `InstrumentTrackRenderPathTest.cpp(415)`, after the product patch
  was reversed with `git apply -R logs/fix.patch` (`EXIT=0`) and rebuilt
  (`build-2-red-reverted.log` `EXIT=0`). GREEN: restored with `git apply logs/fix.patch`
  (`EXIT=0`), rebuilt (`build-3-green-reapplied.log` `EXIT=0`) and
  `test-3-green-reapplied.log` `CTEST_EXIT=0` (1/1); the same test also passed before the
  reversal (`test-1-green.log`, `EXIT=0`).
- **The test is deterministic.** No wall-clock timing, sleeps, timers or second thread. The
  seam is the branch's existing thread-local allocation probe, wrapped by the train's
  `countAllocationsOf` around one render call with fixed inputs: 64 frames, one note at key
  60, a fixed `(frame % 7)/7 - 0.5` signal, and the filter type as the only variable, reached
  through the saved sound-shaping element.
- **The fix is at the cause and complete.** `n->m_filter` has exactly one user,
  `InstrumentSoundShaping::processAudioBuffer`. `setFilterType`'s other callers use the
  unchanged one-argument overload (`plugins/DualFilter/DualFilter.cpp`,
  `plugins/LOMM/LOMM.cpp`, `tests/src/plugins/PluginPortsMigrationTest.cpp:1715`) and both
  `BasicFilters` slots of that test pass (`test-5-plugin-slots.log`, 4 passed, `EXIT=0`). The
  header declaration and the definition changed together and every target that includes the
  headers was rebuilt (`build-4-family.log`: `zene` plus five test binaries, `EXIT=0`).
- **No collateral damage.** Saved projects: `loadSettings` untouched; the new overload is
  additive and defaults to the old behaviour; the related family is 4/4
  (`test-4-family.log`, `EXIT=0`) and the plugin slots 4/4 (`test-5-plugin-slots.log`).
- **Audio thread.** The changed paths are
  `InstrumentSoundShaping::processAudioBuffer` and the note handle's members; the diff adds
  `std::optional::emplace` of already-allocated storage and a pointer pass-through — no
  allocation, free, lock, log, signal or I/O. No Qt signal is emitted from a model setter
  here.
- **Completeness / edge cases.** Plain and double filter types both covered; a note that
  already has filter state (second and later periods) takes the unchanged path; the filter-off
  path is the dry reference in the same slot; the models are reached through the project-load
  path, so a re-opened project lands in the same state. Not driven: a live MIDI-input note
  with the filter enabled, which shares this `processAudioBuffer` with the clip-note path the
  slot exercises.
- **Undo.** No command, model write or undo step is added.
- **ALREADY-FIXED / FALSE-POSITIVE** does not apply: the defect is present at FIX-BASE
  (`InstrumentSoundShaping.cpp:140-144`, `NotePlayHandle.h:58`, `BasicFilters.h:286-291`) and
  the RED run measures it.
- **Sibling commands.** The diff touches no `ControlCommands*`, `ControlRegistry*`,
  `ControlReversibilityTable*` or `commands_snapshot.json` file; there is no sibling command
  set to reconcile.
- **Qt 5.15 / MSVC / macOS.** `std::optional` (C++17), `<optional>`, and an unchanged
  one-argument overload; no Qt-6-only API, no platform headers, no `std::filesystem`.
- **Gates.** `feature_check.py` `EXIT=0`, `RESULT: PASS` (table above), all eight rows.

## Other findings

- `include/BasicFilters.h` now keeps the active stage as a raw pointer beside the owning
  `std::unique_ptr`. `BasicFilters` stays non-copyable through the unique_ptr; a moved-from
  object would carry a dangling `m_subFilter`, which no caller does today (all construction is
  in place).
- `src/core/NotePlayHandle.cpp:92` still allocates `BaseDetuning` with `new` in the
  `NotePlayHandle` constructor, on whichever thread acquires the note. Pre-existing, outside
  this finding, not changed.
- `InstrumentSoundShaping::processAudioBuffer` still builds two `QVarLengthArray<float>` per
  call (`:134-135`). Within `DEFAULT_BUFFER_SIZE` frames they use the inline preallocation, so
  the engine's own periods do not allocate; a longer injected block would. Pre-existing, not
  changed here.
- `bugs/qwen-new-p9-188` @ `0e0f9a0667` is the canonical version of this fix and is still not
  landed; when the queue takes it, it must supersede this cluster's `NotePlayHandle.h` and
  `InstrumentSoundShaping.cpp` hunks rather than stack a second filter member.
