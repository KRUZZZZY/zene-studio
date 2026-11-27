FIXED

# Cluster new-p10-389: repeated sub-scene track IDs cost a temporary per name

The finding is real on this branch (`bugs/qwen-new-p10-389`, no commits before this one; base
`050/m0-train-54` = `23cd3568d9a36b46186ada831ed4f536e29749f2`). `SubScene::restoreState` read the
`tracks` attribute with `QString::split()` and pushed one `std::vector<int>` entry per name, so an attribute
that names two columns a million times cost a `QString` and a vector entry per name - tens of MiB - for a
sub-scene that resolves to two columns. The values are range-checked against `MaxTracks` (256), so the parse
can never produce more than 256 entries; the temporary was the only thing proportional to the attribute.

## Evidence (file:line on this branch)

| | Before | After |
|---|---|---|
| The parse | `src/core/SessionModel.cpp:184-201` (`git show HEAD:src/core/SessionModel.cpp`): `:190` `element.attribute("tracks").split(QLatin1Char(','), Qt::SkipEmptyParts)`, `:194` `columns.push_back(column)` - one string and one entry per name, deduplicated only later in `normalised()` (`:165-171`) | `src/core/SessionModel.cpp:195-223` `readTrackColumns()`: walks the attribute through a `QStringView`, one `std::array<bool, MaxTracks>` flag per column, appends a column only the first time it is named |
| The reader | `src/core/SessionModel.cpp:228` `bool SubScene::restoreState(...)` with the loop inline | `src/core/SessionModel.cpp:228-238`: the scene attribute as before, `readTrackColumns()` for the columns, then `name`/`scene`/`normalised()` as before |
| Callers (both, no others) | `<session>` undo payload: `src/core/SessionModel.cpp:129` (`restoreSubScenes`); project file: `src/core/SessionSubScenes.cpp:68` (`readRows`) | unchanged, both fixed by the one change |
| Regression test | - | `tests/src/core/SessionSubSceneTest.cpp:388` `repeatedTrackIdsParseWithinABoundedTemporary()` |

`git show HEAD:src/core/SessionModel.cpp` at `:190` is the code the finding describes at the historical
line 148. `MaxTracks = 256` is `src/core/SessionModelPrivate.h:187`; the two call sites above are the only
readers of the `<z:subscene tracks>` attribute (`git grep` was unavailable; searched with the fff tools).

### Why the fix is at the cause and complete

- The bounded result is exactly what the format can express: a column is a number in `[0, MaxTracks)`, so a
  row has at most `MaxTracks` distinct columns and deduplicating during the walk is the cap. No total-count
  limit was added, so a file with repeats still loads (behaviour unchanged for every input that loaded
  before); the repeats are dropped instead of being accumulated first.
- Nothing else changed: `normalised()` still sorts and enforces the documented shape, `saveState` is
  untouched, the `<z:subscenes>` section version and the `<session>` block version are untouched, and no
  command, undo step or audio-thread path is touched (`restoreState` runs on the loader/UI thread only).
- Both callers (`restoreSubScenes`, `SessionSubScenes::readRows`) go through this one function, so the
  project-file load and the undo payload get the same bound.
- `QStringView::toInt` replaces `QString::toInt` per name; I checked on this box (Qt 6.12.0) that the two
  agree on 21 edge cases - `0`, `+3`, `-1`, `256`, ` 0`, `0 `, `"   "`, `0x2`, `1e3`, `00007`, `-0`,
  `\t5\n`, `999999999999999999999`, and the split shapes `""`, `","`, `0,,2,`. The same call is already
  used in this tree at `src/core/ClipEdits.cpp:142`, so it is not a Qt-6-only API.

## Test matrix

| Path | Covered by |
|---|---|
| normal | `theInPlaceParseReadsWhatTheSplitLoopRead()` (`:446`): the shipped shape `0,2`, `2,0,0,2`, empty parts, `+3`, `00007`, surrounding space - each compared against `columnsAsTheSplitLoopReadThem()` (`:133`), the split loop kept as the reference |
| failure | same slot: `-1`, `256`, `x`, `0,x`, `"   "`, `3 3` are refused exactly as the split loop refused them; `aNonNumericSubSceneRowIsRefusedNotSceneZero()` still passes (refusal leaves `*this` unchanged) |
| exhaustion / bounded temporary | `repeatedTrackIdsParseWithinABoundedTemporary()` (`:388`): 2,000,000 repeated valid names, parsed with the process address space capped 32 MiB above its current size; must succeed and yield `{0, 2}` |
| reconfiguration / tail | same slot: a long attribute whose last name is valid still reads it (`…,5` -> `{0,2,5}`), and one whose tail is `x`, `256` or `-1` is still refused - the dedupe cannot swallow the tail's validation |
| project file | `aRepeatedTracksAttributeInAProjectFileLoadsAsOneColumn()` (`:467`): a `<z:subscenes>` section whose row names `0` 100,000 times loads as one row and re-saves as `tracks="0,2"` |
| audio thread | not applicable: no process/render code touched, no allocation added on any realtime path, no command added, undo untouched |
| platforms | `QStringView`/`qsizetype` are Qt 5.15-and-6 (the tree's minimum is 5.15, `CMakeLists.txt:373`); the capped-memory assertion is Linux-only (`#if defined(Q_OS_LINUX)`) and `QSKIP`s elsewhere, after the platform-independent assertions in the same slot have run |

## Commands and exit codes

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-389`, logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-389.r1/logs/`. Every build sets
`CCACHE_TEMPDIR=…/new-p10-389.r1/tmp/ccache` (the sandbox home is not writable for ccache); nothing else differs.
`zene` was rebuilt before every run below.

| Step | Command | Exit | Log |
|---|---|---:|---|
| Build test, pre-fix | `cmake --build build --target SessionSubSceneTest -j4` | 0 | `build-red-3.log` (BUILD_EXIT=0) |
| **RED** (unfixed product) | `cd build/tests && ctest -R '^SessionSubSceneTest$' --output-on-failure` | **8** | `test-red-2.log`: `FAIL!  : SessionSubSceneTest::repeatedTrackIdsParseWithinABoundedTemporary() 'parsed' returned FALSE. (the parser allocated a temporary entry per repeated column name)`; `0% tests passed, 1 tests failed out of 1` |
| Build with fix | `cmake --build build --target zene SessionSubSceneTest -j4` | 0 | `build-green-1.log` |
| **GREEN** | `ctest -R '^SessionSubSceneTest$' --output-on-failure` | **0** | `test-green-1.log`: `100% tests passed out of 1` |
| Family, first pass | `cmake --build build --target SessionModelTest SessionMalformedAttributeTest SessionSubSceneGridTest SessionLibrarySaveTest SessionCheckpointTest -j4`; `ctest -R '^(SessionSubSceneTest\|SessionModelTest\|SessionMalformedAttributeTest\|SessionSubSceneGridTest\|SessionLibrarySaveTest\|SessionCheckpointTest)$' --output-on-failure` | 0 / 0 | `build-family-1.log`, `test-family-1.log`: `100% tests passed out of 6` |
| Complexity refactor (walk moved into `readTrackColumns()`, so no function is over CCN 10) | `cmake --build build --target zene SessionSubSceneTest SessionModelTest SessionMalformedAttributeTest -j4`; `ctest -R '^(SessionSubSceneTest\|SessionModelTest\|SessionMalformedAttributeTest)$' --output-on-failure` | 0 / 0 | `build-green-2.log`, `test-green-2.log`: `100% tests passed out of 3` |
| Proof: save patch | `git diff -- src/core/SessionModel.cpp > …/logs/fix.patch` | 0 | `fix.patch`, 81 lines |
| Proof: revert product | `git apply -R …/logs/fix.patch` | 0 | test file stayed modified |
| Build, reverted | `cmake --build build --target zene SessionSubSceneTest -j4` | 0 | `build-4b2-reverted.log` |
| **Reverted: must FAIL** | `cd build/tests && ctest -R '^SessionSubSceneTest$' --output-on-failure` | **8** | `test-4b2-reverted.log`: same `FAIL!` line as RED |
| Proof: re-apply | `git apply …/logs/fix.patch` | 0 | |
| Build, fixed | `cmake --build build --target zene SessionSubSceneTest -j4` | 0 | `build-4b2-fixed.log` |
| **Re-applied: must PASS** | `ctest -R '^SessionSubSceneTest$' --output-on-failure` | **0** | `test-4b2-fixed.log`: `100% tests passed out of 1` |
| Family with the final code | `cmake --build build --target SessionModelTest SessionMalformedAttributeTest SessionSubSceneGridTest SessionLibrarySaveTest SessionCheckpointTest -j4`; `ctest -R '^(SessionSubSceneTest\|SessionModelTest\|SessionMalformedAttributeTest\|SessionSubSceneGridTest\|SessionLibrarySaveTest\|SessionCheckpointTest)$' --output-on-failure` | 0 / 0 | `build-family-2.log`, `test-family-2.log`: `100% tests passed out of 6` |

One earlier attempt is part of the record: my first version of the test used the allocation probe
(`tests/src/core/AllocationProbe.h`) and failed to link (`build-red-1.log`, undefined
`lmms::test::tlAllocationCount`) because `lmms_link_allocation_probe` scans the test source at configure time
and this lane may not reconfigure (`cmake -S . -B build` -> `bunny-guard: configuring is the parent's job`,
EXIT=97, `build-red-2.log`). I then measured what the probe can see, with a scratch program in
`$TMPDIR`: `QString::split` on 100,001 parts counted **0** allocations (Qt's containers allocate through
`malloc`, which `docs/KNOWN-LIMITATIONS.md` "The allocation probe" says the probe does not count), while the
`std::vector` growth counted 18. A count therefore cannot witness this bug, so the test uses the
process-address-space cap that the sibling fix for the same bug shape already uses
(`docs/qwen-fixes-2026-10/cluster-new-p9-7-port.md`, `tests/src/core/ClipEditsTest.cpp:225`).

## Gates

| Gate | Command | Exit | Notes |
|---|---|---:|---|
| all gates (wrapper) | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **1** | blocked before any gate ran: it checks out the base commit in its own baseline tree and the lane guard refuses (`bunny-guard: 'git -C …/gate-baselines/tree checkout …' is not allowed in a Bunny lane`, `CalledProcessError … exit status 97`), `gates-1.log`. Not worked around; the rows below are the same commands it runs. |
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 | `gate-fork-sources.log` |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 | `gate-all-sources.log` |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 | `gate-no-upstream-regression.log` |
| check-namespace | `tests/scripted/check-namespace` | 0 | `gate-check-namespace.log` |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 | `gate-no-tautology.log` |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 | `gate-doc-figures.log` |
| complexity | `bash tests/complexity-gate.sh --check` | **2** on my tree **and 2** on pristine HEAD | `lizard is not installed — run: pip install lizard` (`gate-complexity-mine.log`, `gate-complexity-base.log`); `pip install` is refused by PEP 668. Pre-existing, identical before and after. `readTrackColumns()` is CCN 9 and `SubScene::restoreState()` CCN 4 by hand count against the target of 10, and neither is in the baseline, which is what `--check` compares against. |
| file-length | `bash tests/file-length-gate.sh --check` | 0 on my tree, 0 on pristine HEAD | `gate-file-length-mine.log`, `gate-file-length-base.log`: `PASS (check mode: no regressions; baseline not written)` |

The pristine-HEAD comparison used `git archive HEAD \| tar -x -C $TMPDIR/head-gates` (no checkout, no stash).

## Registration

No new files. `src/core/SessionModel.cpp` is a fork file already listed at `tests/fork-sources.txt:2246`;
`tests/src/core/SessionSubSceneTest.cpp` is already listed with its reason at
`tests/upstream-modifications.txt:5555`. `fork-sources-gate.sh` exits 0.

## Files committed

- `src/core/SessionModel.cpp`
- `tests/src/core/SessionSubSceneTest.cpp`
- `docs/qwen-fixes-2026-10/cluster-new-p10-389.md`

## Self-check

`python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p10-389` (`submit-check-1.log`):
`PASS` commits on the branch, `PASS` working tree clean, `PASS` report, `PASS` tests added or changed,
`FAIL` gates (feature_check.py) - the last one is the lane-guard block documented above, not a code result.
Its ASK items, answered in order:

1. *Does the regression test FAIL with the product change reverted and PASS with it?* Yes. `fix.patch`
   (81 lines, `git diff -- src/core/SessionModel.cpp`), `git apply -R fix.patch` (EXIT=0), rebuild
   (`build-4b2-reverted.log`, BUILD_EXIT=0), run -> **EXIT=8**, `FAIL!  :
   SessionSubSceneTest::repeatedTrackIdsParseWithinABoundedTemporary() 'parsed' returned FALSE. (the parser
   allocated a temporary entry per repeated column name)` (`test-4b2-reverted.log`). `git apply fix.patch`
   (EXIT=0), rebuild (`build-4b2-fixed.log`, BUILD_EXIT=0), run -> **EXIT=0**, `100% tests passed out of 1`
   (`test-4b2-fixed.log`).
2. *Is the test deterministic (no wall-clock, sleeps or races)?* Yes: the witness is arithmetic - 2,000,000
   names need ~96 MiB for a string and an entry each, the cap is the process's own page count + 32 MiB, and
   the parse is a single call on the test thread. No clock, no sleep, no second thread;
   `SessionScheduler` is driven by explicit `processAudio()` calls in this binary, so nothing else allocates
   during the capped window. Local TSan does not run on this box (brief), so that is reasoning, not a
   measurement. Platform-independent assertions in the same slot run before the Linux-only cap.
3. *Is the fix at the cause and complete - every caller and sibling checked?* Yes: both readers of
   `<z:subscene tracks>` go through `SubScene::restoreState` (`src/core/SessionModel.cpp:129` `restoreSubScenes`
   for the `<session>` undo payload, `src/core/SessionSubScenes.cpp:68` `readRows` for the project file) and
   both get the bound from the one change. `SubScene::normalised()` and `saveState()` are unchanged; their
   other caller is the command path (`src/core/ControlCommandsSessionSubScenes.cpp:78`), fed by a JSON array,
   not by this attribute. No header changed, so no includer needed a rebuild beyond the products listed above.
4. *No collateral damage?* The acceptance and refusal rules are unchanged and pinned by
   `theInPlaceParseReadsWhatTheSplitLoopRead()` (`:446`), which compares the new parse against the split loop
   kept as a reference over 17 attribute shapes including empty parts, signs, whitespace, out-of-range and
   non-numeric names; `aNonNumericSubSceneRowIsRefusedNotSceneZero()` and `SessionMalformedAttributeTest` still
   pass. A file with repeats still loads (no total-count limit was added); only the temporary is bounded, and
   the project-file slot proves the re-save writes the normalised `tracks="0,2"`.
5. *ALREADY-FIXED / FALSE-POSITIVE?* Not claimed; the verdict is FIXED against the code shown at
   `src/core/SessionModel.cpp:184-201` in `git show HEAD:src/core/SessionModel.cpp`.

The one remaining `FAIL` is `feature_check.py` itself: it stops in `base_listings()` because the lane guard
refuses `git -C …/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9…` (`gates-1.log`, exit 97,
`CalledProcessError`), before any gate runs. It is not worked around: the six simple gates were run directly
(all exit 0, logs `gate-*.log`) and both ratchets were run on my tree and on a pristine `HEAD` export
(`git archive HEAD | tar -x -C $TMPDIR/head-gates`): file-length exits 0 on both, complexity exits 2 on both
with `lizard is not installed` (and `pip install` is refused by PEP 668). Same guard block as the configure
refusal (`build-red-2.log`, CONFIGURE_EXIT=97). No command file changed, so no sibling commands apply.

## Other findings

- `tests/src/core/AllocationProbe.h`'s counter cannot see Qt container temporaries at all (measured above:
  `QString::split` of 100,001 parts counted 0). Any future "unbounded temporary" regression in a Qt
  container needs the address-space witness, not the probe. `docs/KNOWN-LIMITATIONS.md` states the rule, but
  nothing in the tree checks that a new allocation test is not vacuous for Qt code.
- Same shape, untouched here (outside this bug): `src/core/TrackContainerFolders.cpp:163` splits a set
  element's `tracks` attribute, and `src/core/EditLocks.cpp:221` parses one, both without an entry bound.
