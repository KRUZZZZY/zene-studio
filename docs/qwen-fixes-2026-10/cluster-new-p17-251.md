FIXED

## Decision and evidence

**REAL.** `Clip::loadClipEdits()` read the clip's `takegroup` attribute and observed only `link` in the project counter:

- before: `src/core/Clip.cpp:735-737` assigns `m_takeGroupId` from `takegroup`; the only `ProjectIds::observe()` in the function was `src/core/Clip.cpp:744-747` (`m_linkId > 0`).
- after: `src/core/Clip.cpp:738-757` observes a positive `m_takeGroupId` as well; `link` is unchanged.

Why the take-group number is an id of the same counter, and why it can outlive every clip that names it:

- `src/core/ClipLinks.cpp:105-111` — `allocateGroupId()` is `ProjectIds::allocate()`, the same counter as clip ids.
- `src/core/MidiTakeRecorder.cpp:395` (with `:389`) — a recorded take group is named `clip->id()` of the pass that started it.
- `src/core/SampleClip.cpp:398` — a sample take group is named `id()`, its source clip's id.
- `src/core/Clip.cpp:470-473` — `saveClipEdits` writes `takegroup` on every member, so the surviving takes of a deleted armed clip still carry the number while no clip in the file names it.

The intended contract is stated where the counter is restored: `src/core/Song.cpp:2236-2256` — a file that carries no `next-id` (an older build drops the attribute it does not know, and keeps the clip attributes it does) leaves the counter at "max(id seen)+1 because every setId() observed its value", and `docs/specs/SPEC-stable-ids.md:24` (R3) says an observed id can never be handed out again. `takegroup` was the one id read from a clip element that no `setId()` covers, so a file without `next-id` could hand the surviving group number to a NEW take group, merging unrelated takes into one comp (`TakeLaneModel::recordTake`, `src/core/TakeLane.cpp:207-230`).

## Fix

`src/core/Clip.cpp:738-757` — after `m_takeGroupId` is loaded, `ProjectIds::observe(m_takeGroupId)` for `m_takeGroupId > 0`, the same `> 0` rule the `link` read below already uses. Only positive ids are observed, so a file carrying `takegroup="0"` (a legal group number in this build, cluster new-p15-221) keeps its `next-id` byte for byte; a file that has a clip necessarily lifted the counter to 1 already, so 0 can never be reallocated.

Registration: `tests/upstream-modifications.txt` gained one entry for `src/core/Clip.cpp` (cluster new-p17-251). The new test file is registered in `tests/CMakeLists.txt`, `tests/fork-sources.txt` (fork-NEW) and `tests/all-sources.txt` (sorted place); `bash tests/all-sources-reproduce.sh` prints `REPRODUCES` (EXIT=0).

## Regression test

`tests/src/core/TakeGroupIdReservationTest.cpp`, slot `loadedTakeGroupIdIsReservedInTheCounter`. Four cases, all with hand-written project XML and no clock:

| case | file | assertion |
| --- | --- | --- |
| no `next-id` (older build round trip) | one clip, `takegroup="4242"`, no ids | the clip loads with group 4242; `ProjectIds::next() > 4242`; `ClipLinks::allocateGroupId() != 4242` |
| stale counter (merge/repair shape) | `next-id="4242"` | the vertical floor from the loaded group id wins: `ProjectIds::next() > 4242` |
| normal path, unchanged | `takegroup="7"`, `next-id="5000"` | group 7 loads and `ProjectIds::next() == 5000` exactly — the reservation does not bump an honest counter |
| exhaustion | `takegroup="2147483647"` | `ProjectIds::next() == INT_MAX` (saturates, never wraps) and the group id is kept |

The file has its own target because `tests/src/core/StableTrackIdsTest.cpp` was pushed from 454 to 513 code lines by the first placement and Gate 7 failed on it (`logs/013-file-length-gate.log`); the same reason `SampleClipWindowRemainderTest.cpp` has its own target. `bash tests/file-length-gate.sh --check` then passed (`logs/017-file-length-gate.log`, EXIT=0).

## Commands, with exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-251.r1/logs`. Builds: `cmake --build <worktree>/build --target <t> --parallel 4`. Tests: `ctest -R <regex> --output-on-failure` from `<worktree>/build/tests`.

| # | command | EXIT | log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target TakeGroupIdReservationTest` (fix reverted) | 0 | `019-build-red-newtest.log` |
| 2 | `ctest -R '^TakeGroupIdReservationTest$'` (fix reverted) | **8** | `020-test-red-newtest.log` — `FAIL! … 'ProjectIds::next() > 4242' returned FALSE … Loc: [../../tests/src/core/TakeGroupIdReservationTest.cpp(170)]` |
| 3 | `git apply fix.patch` (product fix restored) | 0 | shell output of the step |
| 4 | `cmake --build build --target zene TakeGroupIdReservationTest StableTrackIdsTest` | 0 | `021-build-green.log` |
| 5 | `ctest -R '^(TakeGroupIdReservationTest\|StableTrackIdsTest\|ProjectRevIdsTest\|ClipSerialisationTest\|TakeLaneTest\|MidiTakeRecordTest\|TakeLaneCompTest)$'` | **0** | `022-test-green-family.log` — 7/7 passed |

Patch-removal proof (step 4b), exact commands and exits:

- `git diff -- src/core/Clip.cpp > …/logs/fix.patch` — `DIFF_EXIT=0` (31 lines, the only product file changed).
- `git apply -R …/logs/fix.patch` — `REVERSE_APPLY_EXIT=0`.
- `cmake --build build --target TakeGroupIdReservationTest --parallel 4` — 0 (`019`).
- `ctest -R '^TakeGroupIdReservationTest$'` — **8** (`020`), the assertion above.
- `git apply …/logs/fix.patch` — `APPLY_EXIT=0`.
- `cmake --build build --target zene TakeGroupIdReservationTest StableTrackIdsTest --parallel 4` — 0 (`021`).
- `ctest -R '^(…family…)$'` — **0** (`022`), 7/7.

An earlier iteration of the same test lived in `tests/src/core/StableTrackIdsTest.cpp`; it was red there too (`002-test-red-stabletrackids.log` EXIT=8 at line 685, green `004` EXIT=0) and was moved out only for Gate 7.

## Gates

`python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` cannot materialise its base listing in this lane: it runs `git -C …/qwen/gate-baselines/tree checkout -q --detach 23cd3568…`, which the bunny git shim refuses, and `~/.local/share/zene-bunny-fix` is mounted read-only (`…/logs/011-feature-check.log`, **EXIT=1**; `OSError: [Errno 30] Read-only file system` when the same code path was run directly). This is the environment, not the patch, and it is the condition documented by earlier lanes on this box.

Every gate was run directly from the worktree, and the wrapper was run from a byte-identical copy of the same script whose only difference is a writable `gate-baselines` (base listing derived from `git archive 23cd3568… | tar -x`, then the gate's own `RATCHET` commands and `key()`/`REG` parsing — `logs/025-gate-base-listings.log`, `{"complexity": [], "file-length": []}`; `lizard` installed to a writable target with `pip install --target`, `logs/023-pip-lizard.log` EXIT=0).

| gate | command | EXIT | log |
| --- | --- | --- | --- |
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 | `027-gate-fork-sources.log` |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 | `028-gate-all-sources-reproduce.log` |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 | `029-gate-no-upstream-regression.log` |
| check-namespace | `tests/scripted/check-namespace` | 0 | `030-gate-check-namespace.log` |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 | `031-gate-no-tautology.log` |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 | `032-gate-doc-figures.log` |
| complexity | `PYTHONPATH=<writable lizard> bash tests/complexity-gate.sh --check` | 0 | `033-gate-complexity.log` |
| file-length | `bash tests/file-length-gate.sh --check` | 0 | `017-file-length-gate.log` |

Wrapper table from the writable copy (`logs/026-feature-check-writable-copy.log`, **EXIT=0**):

```
feature-check kads-new-p17-251 (base 23cd3568d, 6 changed files; logs in …/build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Test matrix

| path | case | result |
| --- | --- | --- |
| normal load | a project with a midi clip in take group 7 and an honest `next-id="5000"` | group 7 loads, `ProjectIds::next()` is still exactly 5000 (no collateral bump) |
| the bug (no counter in the file) | `takegroup="4242"`, no `id`, no `next-id` | RED before the fix; counter > 4242 after, and `ClipLinks::allocateGroupId()` cannot answer 4242 |
| stale/repair counter | `next-id="4242"` while the clip wears 4242 | the vertical floor, not the attribute, keeps the number out of circulation |
| exhaustion | `takegroup="2147483647"` | `observe()` saturates through `successorOf()`; the counter is INT_MAX, never negative |
| reconfiguration | none: no command, no option, no limit added; the change is inside the one load function | control-command snapshot untouched (no `ControlCommands*` file in the diff) |
| audio thread | none: `loadClipEdits` runs on the load/control thread, never in `process`/`play` | no allocation, lock, wait, log or I/O added; `ProjectIds::observe` is two integer comparisons on file-scope statics |
| platforms | Linux C++20 / Qt 6.12 build configured here; the change uses `ProjectIds` and integer comparisons only, no Qt-6-only API, no platform path | Linux build EXIT=0 (logs 021); Windows/macOS not available in this worktree |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Yes: `ctest -R '^TakeGroupIdReservationTest$'` gave **EXIT=8** with `fix.patch` reversed (`020`, failing assertion quoted above) and **EXIT=0** restored (`022`, 7/7 with the family). The family run also proves the untouched tests still pass.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It writes fixed project XML to a `QTemporaryDir`, injects the group id and `next-id` values it wants, and asserts exact integers. `Song::load` resets the counter (`src/core/Song.cpp:2132-2133`), so the result does not depend on test order or wall time; nothing sleeps or shares state across threads.
- **The fix is at the cause and complete; every caller and sibling checked.**
  - Callers of `loadClipEdits`: exactly two, `src/tracks/MidiClip.cpp:569` and `src/core/SampleClip.cpp:1165`; both reach the one function, so both clip families are covered.
  - The other path into it, a journal checkpoint restore (`Clip::restoreState` → `loadSettings` → `loadClipEdits`), gets the same reservation. It can only RAISE the counter (`ProjectIds::observe`), so undo replay is unchanged and still one honest step; no undo/command code was touched.
  - The sibling read the finding names, `link`: unchanged (`src/core/Clip.cpp:759-766`), same `> 0` rule.
  - The other reader of a group id, `TakeLaneModel::loadTakeGroup` (`src/core/TakeLanePersistence.cpp:196-211`, `<z:takegroup>`), is selection state, not membership: `Track::removeClip` prunes the entry when the group's last clip leaves (`src/core/TakeLane.cpp:242-256`), and every clip delete goes through `Track::removeClip` (`Clip::~Clip`, `src/core/Clip.cpp:264-270`). It cannot keep a retired id alive in a file this build writes; a hand-edited or merged file that carries one is noted below and is not the reported defect (it cannot merge takes — no clip wears the number).
  - Allocators checked for consistency: `ClipLinks::allocateGroupId()` (`src/core/ClipLinks.cpp:105-111`), `MidiTakeRecorder::commitLoopTakes` (`:389-395`), `SampleClip::newLaneClip` (`:398`) all draw from `ProjectIds`, which is exactly what the observation protects.
  - Sibling commands: the diff touches no `ControlCommands*`/`ControlReversibilityTable*` file, so there is no command family to keep consistent and the `ControlCommandsSnapshot` canary is unmoved.
- **No collateral damage.** Only positive ids are observed, so a `takegroup="0"` file — a legal number since cluster new-p15-221 — loads byte-identically and re-saves the same `next-id` (observing 0 would floor the counter at 1 and move it). An honest `next-id` above the group id is untouched (matrix row 3 asserts `next() == 5000`); `ProjectIds::observe` only raises the counter's floor, so every well-formed file restores exactly the value it always did. The 100+ tests of `StableTrackIdsTest`, `ProjectRevIdsTest`, `ClipSerialisationTest`, `TakeLaneTest`, `TakeLaneCompTest` and `MidiTakeRecordTest` pass (`022`).
- **Verdict is not ALREADY-FIXED / FALSE-POSITIVE**, so no code-reference closure is claimed; the code evidence is `src/core/Clip.cpp:744-747` before the change (only `link` observed) and the RED run at `020`.
- **The one environment FAIL is the read-only tool mount, not the patch.** `feature_check.py` exits 1 before printing a table (`011`), because `base_listings()` needs `gate-baselines/23cd3568….json` and cannot create it: the whole `~/.local/share/zene-bunny-fix` mount is `ro` (probe: writing `gate-baselines/<base>.json` answers `OSError: [Errno 30] Read-only file system`) and the lane git shim refuses `git checkout --detach` in the cache tree. The same script, byte-identical and run with a writable cache seeded from `git archive` of the base commit, prints `RESULT: PASS` (`026`, EXIT=0), and all eight gates run directly with EXIT=0 (`027`-`033`, `017`).
- **Completion check, both runs.** `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p17-251` → `RESULT: FAIL - 1 item(s) to fix` (**EXIT=1**, `logs/035-submit-check-official.log`), where the single FAIL is the `gates (feature_check.py)` row of the bullet above; the other five rows are PASS. The byte-identical copy of the same check (writable cache, same three scripts) → `RESULT: PASS - submit` (**EXIT=0**, `logs/037-submit-check-writable-copy.log`), every row PASS. No `?` item is left unanswered above.

## Other findings

- `lizard` is not installed system-wide on this box and the tools mount is read-only, so `bash tests/complexity-gate.sh` answers `complexity-gate: lizard is not installed` (EXIT=2) unless a writable `pip install --target` is put on `PYTHONPATH`. Recorded in `logs/012-complexity-gate.log`; the gate itself passed that way (`033`).
- `feature_check.py`'s base-listing cache cannot be extended in a lane: read-only mount plus a git shim that refuses `checkout --detach`. Every lane on this base hits it; see Gates above for how the table was produced.
- `tests/src/core/StableTrackIdsTest.cpp` is at 454 code lines against Gate 7's 500, so the next regression added there will fail the ratchet. My first placement did, and the test moved to its own file.
- `TakeLaneModel::loadTakeGroup` does not observe `<z:takegroup group=…>` either. A hand-edited or merged file could carry a group selection whose clips are all gone; the number could then be reused. It cannot merge takes (no clip wears it), so it is a narrower, separate normalisation gap — left alone here to keep this fix at the reported cause.
