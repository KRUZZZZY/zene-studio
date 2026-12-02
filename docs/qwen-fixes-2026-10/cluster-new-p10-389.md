FIXED

# Cluster new-p10-389: repeated sub-scene track IDs cost a temporary per name

The finding is real on this branch (`bugs/qwen-new-p10-389`). `SubScene::restoreState` read the `tracks`
attribute with `QString::split()` and pushed one `std::vector<int>` entry per name, so an attribute that names
two columns a hundred thousand times cost a `QString` and a vector entry per name - about 1 MiB of vector for a
sub-scene that resolves to two columns. The values are range-checked against `MaxTracks` (256), so the parse can
never produce more than 256 entries; the temporary was the only thing proportional to the attribute.

## Round 2: the three WEAKENING items are gone

Round 1's regression test proved the bound by lowering `RLIMIT_AS`, which needed three `QSKIP`s (no `/proc`,
no room under the hard limit, not Linux). The submit check flagged all three as added skips, and it is right:
a test that can skip is not a regression test.

The witness is now the allocation probe's byte total. The probe counted calls, which cannot see a geometrically
growing container (100,001 `push_back`s are 18 calls - measured - but ~1 MiB), so `tests/src/core/AllocationProbe`
now also counts the bytes each counted allocation asked for (`tlAllocationBytes`, thread-local, same arming
window; the count and free counting are unchanged). The test arms the probe around one `restoreState` call and
asserts the bytes it asked the heap for stay at or under 4 KiB while it reads 100,001 names that resolve to two
columns. No clock, no threads, no `RLIMIT`, no platform guard, no skip: the same assertion runs on every platform
the probe builds on (Linux, macOS, MSVC - `malloc`/`posix_memalign`/`_aligned_malloc`).

Product code is unchanged from round 1 (the round-1 commit `b9ed03ed6e`); round 2 adds the probe's byte counter
and rewrites the test's bounded-memory assertion.

## Evidence (file:line on this branch)

| | Where | What |
|---|---|---|
| The defect, before | `src/core/SessionModel.cpp:184-201` in `git show 23cd3568d9:src/core/SessionModel.cpp`: `:190` `element.attribute("tracks").split(QLatin1Char(','), Qt::SkipEmptyParts)`, `:194` `columns.push_back(column)` | one string and one entry per name, deduplicated only afterwards in `normalised()` (`:165-171`) |
| The fix | `src/core/SessionModel.cpp:195-223` `readTrackColumns()`; `:228-238` `SubScene::restoreState()` | walks the attribute through a `QStringView` with one `std::array<bool, MaxTracks>` flag per column and appends a column only the first time it is named; `restoreState` keeps the scene check and `normalised()` as before |
| Callers (both) | `src/core/SessionModel.cpp:129` (`restoreSubScenes`, the `<session>` undo payload); `src/core/SessionSubScenes.cpp:68` (`readRows`, the `<z:subscenes>` project section) | the only readers of `<z:subscene tracks>`; both get the bound from the one function |
| The probe's byte total | `tests/src/core/AllocationProbe.h:57` (`tlAllocationBytes`), `:69-78` (`noteAllocation(std::size_t)` adds the size), `:84-89` (`resetAllocationCount()` zeroes it); `tests/src/core/AllocationProbe.cpp:40` (definition), `:95`, `:109`, `:122` (the three replacement `operator new` forms pass their size; the array and aligned forms forward to those, so each allocation is counted once) | additive: `tlAllocationCount` and `tlFreeCount` behave exactly as before |
| The regression test | `tests/src/core/SessionSubSceneTest.cpp:370` `repeatedTrackIdsParseWithinABoundedTemporary()` | arms the probe, one `restoreState` over 100,001 repeated names, asserts `tracks == {0, 2}` and `tlAllocationBytes <= 4096`; then the tail and refusal checks |

## Test matrix

| Path | Covered by |
|---|---|
| normal | `theInPlaceParseReadsWhatTheSplitLoopRead()` (`:410`): shipped shape `0,2`, `2,0,0,2`, empty parts, `+3`, `00007`, surrounding space - each compared against `columnsAsTheSplitLoopReadThem()` (`:116`), the split loop kept as the reference |
| failure | same slot: `-1`, `256`, `x`, `0,x`, `"   "`, `3 3` refused exactly as the split loop refused them; `aNonNumericSubSceneRowIsRefusedNotSceneZero()` still passes and refusal leaves `*this` unchanged |
| exhaustion / bounded temporary | `repeatedTrackIdsParseWithinABoundedTemporary()` (`:370`): 100,001 repeated valid names, `tlAllocationBytes <= 4096` with the result `{0, 2}`; measured 1,048,572 bytes on the unfixed code |
| reconfiguration / tail | same slot: a long attribute whose last name is valid still reads it (`…,5` -> `{0,2,5}`); one whose tail is `x`, `256` or `-1` is still refused, so the dedupe cannot swallow the tail's validation |
| project file | `aRepeatedTracksAttributeInAProjectFileLoadsAsOneColumn()` (`:431`): a `<z:subscenes>` section whose row names `0` 100,000 times loads as one row and re-saves as `tracks="0,2"` |
| audio thread | not applicable: no process/render code touched, no allocation added on any realtime path, no command added, undo untouched. `restoreState` runs on the loader thread |
| platforms | probe and test are platform-neutral (`malloc`/`posix_memalign`/`_aligned_malloc`, no POSIX headers in the test); `QStringView`/`qsizetype` are Qt 5.15-and-6 (minimum `CMakeLists.txt:373`). Nothing is skipped, so the assertion also runs on MSVC and macOS |

## Commands and exit codes

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-389`, logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-389.r2/logs/`. Every build sets
`CCACHE_TEMPDIR=…/new-p10-389.r2/tmp/ccache` (the sandbox home is not writable for ccache); nothing else differs.
`tests/CMakeLists.txt` was touched (content unchanged) so the Makefile re-ran CMake and the probe — which the
test source now includes again — was linked into the test target; the probe object is in
`build/tests/CMakeFiles/SessionSubSceneTest.dir/objects1.rsp`.

| Step | Command | Exit | Log |
|---|---|---:|---|
| Proof: save the product patch | `git show b9ed03ed6e -- src/core/SessionModel.cpp > logs/fix.patch` (99 lines) | 0 | `fix.patch` |
| Proof: revert the product change | `git apply -R logs/fix.patch` | 0 | worktree showed `M src/core/SessionModel.cpp` |
| Build, reverted | `touch tests/CMakeLists.txt && cmake --build build --target zene SessionSubSceneTest AllocationProbeTest -j4` | 0 | `build-red-1.log` |
| **RED: must FAIL** | `cd build/tests && ctest -R '^(SessionSubSceneTest\|AllocationProbeTest)$' --output-on-failure` | **8** | `test-red-1.log`: `FAIL!  : SessionSubSceneTest::repeatedTrackIdsParseWithinABoundedTemporary() 'bytes <= 4096' returned FALSE. (reading 100000 repeated names asked the heap for 1048572 bytes: the parse still keeps a temporary per name)`; `50% tests passed, 1 tests failed out of 2` (`AllocationProbeTest` passed) |
| Proof: re-apply | `git apply logs/fix.patch` | 0 | |
| Build, fixed | `cmake --build build --target zene SessionSubSceneTest AllocationProbeTest SessionModelTest SessionMalformedAttributeTest -j4` | 0 | `build-green-1.log` |
| **GREEN: must PASS** | `cd build/tests && ctest -R '^(SessionSubSceneTest\|AllocationProbeTest\|SessionModelTest\|SessionMalformedAttributeTest)$' --output-on-failure` | **0** | `test-green-1.log`: `100% tests passed out of 4` |
| Family + other probe users | `cmake --build build --target SessionSubSceneGridTest SessionLibrarySaveTest SessionCheckpointTest AudioClipLoopTest MeterTapTest -j4`; `ctest -R '^(SessionSubSceneTest\|SessionModelTest\|SessionMalformedAttributeTest\|SessionSubSceneGridTest\|SessionLibrarySaveTest\|SessionCheckpointTest\|AudioClipLoopTest\|MeterTapTest\|AllocationProbeTest)$' --output-on-failure` | 0 / 0 | `build-family-1.log`, `test-family-1.log`: 9 ran, 9 passed. `AudioClipLoopTest` and `MeterTapTest` also link the probe, so the header change is compiled in other translation units; `AllocationProbeTest` (the probe's own proof) still passes |

## Gates

| Gate | Command | Exit | Notes |
|---|---|---:|---|
| all gates (wrapper) | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **1** | stops before any gate: its baseline step checks out the base commit in its own tree and the lane guard refuses (`bunny-guard: 'git -C …/gate-baselines/tree checkout …' is not allowed in a Bunny lane`, `CalledProcessError … exit status 97`), `gates-1.log`. Not worked around; the rows below are the same commands it runs |
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 | `gate-fork-sources.log` |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 | `gate-all-sources.log` |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 | `gate-no-upstream-regression.log` |
| check-namespace | `tests/scripted/check-namespace` | 0 | `gate-check-namespace.log` |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 | `gate-no-tautology.log` |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 | `gate-doc-figures.log` |
| complexity | `bash tests/complexity-gate.sh --check` | **2** | `complexity-gate: lizard is not installed — run: pip install lizard` (`gate-complexity-mine.log`); `pip install` is refused by PEP 668. Same exit 2 on a pristine `HEAD` export in round 1 (`new-p10-389.r1/logs/gate-complexity-base.log`). By hand count: `readTrackColumns()` CCN 9, `SubScene::restoreState()` CCN 4, `noteAllocation()` CCN 2 - all within the target of 10, none in `tests/complexity-baseline.tsv` |
| file-length | `bash tests/file-length-gate.sh --check` | 0 | `gate-file-length-mine.log`: `PASS (check mode: no regressions; baseline not written)` |

## Registration

No new files. `src/core/SessionModel.cpp` is a fork file already listed at `tests/fork-sources.txt:2246`. The
two inherited probe files are listed at `tests/upstream-modifications.txt:2468` and `:2469`, and both reasons now
name this cluster and what changed (byte total; the size passed through `noteAllocation()`), the file still ends
with a newline. `tests/src/core/SessionSubSceneTest.cpp` is listed with its reason at
`tests/upstream-modifications.txt:5555`. `fork-sources-gate.sh` exits 0.

## Files committed

- `src/core/SessionModel.cpp` (round 1, `b9ed03ed6e`)
- `tests/src/core/AllocationProbe.h`, `tests/src/core/AllocationProbe.cpp`
- `tests/src/core/SessionSubSceneTest.cpp`
- `tests/upstream-modifications.txt`
- `docs/qwen-fixes-2026-10/cluster-new-p10-389.md`

## Self-check

`submit_check.py` items, in the order it asks them:

1. *The regression test FAILS with the product change reverted and PASSES with it (exit codes).* Yes:
   `git apply -R logs/fix.patch` EXIT=0, rebuild EXIT=0, run -> **EXIT=8** with
   `'bytes <= 4096' returned FALSE. (reading 100000 repeated names asked the heap for 1048572 bytes …)`
   (`test-red-1.log`); `git apply logs/fix.patch` EXIT=0, rebuild EXIT=0, run -> **EXIT=0**
   (`test-green-1.log`). 4,096 bytes against 1,048,572 measured on the unfixed code.
2. *The test is deterministic: no wall-clock timing, sleeps or races (name the seam).* The seam is the
   allocation probe's thread-local counters: `resetAllocationCount()`, `tlCountAllocations = true`, one
   `restoreState` call on the calling thread, `tlAllocationBytes` read, disarmed. The value is the allocator's
   own bookkeeping for that one call - no clock, no sleep, no second thread (this test binary drives
   `SessionScheduler::processAudio()` by hand, so nothing else allocates in the window), and the count is why the
   probe now records sizes: 18 calls for 100,001 `push_back`s would not have been a signal.
3. *The fix is at the cause and complete - every caller and sibling checked.* Both readers of
   `<z:subscene tracks>` call `SubScene::restoreState` (`src/core/SessionModel.cpp:129`,
   `src/core/SessionSubScenes.cpp:68`) and get the bound from the one change. `SubScene::normalised()`,
   `saveState()`, the section version and the `<session>` block version are untouched. The probe change is
   additive: the three replacement `operator new` forms pass their requested size and every other counter keeps
   its meaning, which `AllocationProbeTest` confirms (`test-red-1.log`, `test-family-1.log`).
4. *No collateral damage.* Acceptance and refusal are pinned by `theInPlaceParseReadsWhatTheSplitLoopRead()`
   over 17 attribute shapes; a file with repeats still loads (no total-count limit was added - only the
   temporary is bounded); the project-file slot proves the re-save writes the normalised `tracks="0,2"`;
   `SessionModelTest`, `SessionMalformedAttributeTest`, `SessionLibrarySaveTest`, `SessionCheckpointTest` and
   the GUI `SessionSubSceneGridTest` all pass. A limit added to the probe is not a product limit; the probe's
   window is opt-in and used by the existing tests unchanged.
5. *ALREADY-FIXED / FALSE-POSITIVE?* Not claimed. The verdict is FIXED against the code shown at
   `git show 23cd3568d9:src/core/SessionModel.cpp:184-201`.

The one `FAIL` the submit check reports is `feature_check.py` itself, blocked by the lane guard before any gate
runs (`gates-1.log`, exit 97). It is not worked around: its six simple gates were run directly (all exit 0) and
its two ratchets run on this tree - file-length 0, complexity 2 because `lizard` is not installed (the same exit
2 the pristine base gives). No command file changed, so no sibling commands apply.

## Other findings

- The allocation probe counted calls only, so a container that grows geometrically was invisible to it
  (`QString::split` of 100,001 parts counted 0 calls - Qt containers allocate through `malloc`, which
  `docs/KNOWN-LIMITATIONS.md` "The allocation probe" already says the probe does not count; my scratch program in
  round 1 measured it, `new-p10-389.r1/logs/`). `tlAllocationBytes` closes the "grows a lot in few calls" gap for
  C++ allocations; Qt containers are still not counted by it.
- Same shape, untouched here (outside this bug): `src/core/TrackContainerFolders.cpp:163` splits a set element's
  `tracks` attribute, and `src/core/EditLocks.cpp:221` parses one, both without an entry bound.
