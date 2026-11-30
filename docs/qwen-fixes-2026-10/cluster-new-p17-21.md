FIXED

# Cluster new-p17-21: `project.open` reports the errors that occurred, not the distinct messages

**Verdict: FIXED.** `error_count` in `project.open`'s reply was the length of the grouped
`errors` array, while each entry in that array carries its own occurrence count. Five load
failures with the same sentence were reported as `error_count: 1`.

## The defect, with the code that showed it

| Evidence | What it shows |
|---|---|
| `src/core/ControlCommandsProjectFiles.cpp:680` at this branch's base | `result.insert(QStringLiteral("error_count"), errors.size());` - the number of GROUPS |
| `src/core/ControlCommandsProjectFiles.cpp:676-677` (base) | each entry already reported `{message, count}`, `count` being `song->errors().value(message)` |
| `include/Song.h:174-177`, `:923` | `errors()` is `const QHash<QString, int>&`: one key per distinct message, the value is how often it occurred |
| `src/core/Song.cpp:3216-3220` | `Song::collectError()` increments that value on every occurrence |
| `src/core/Song.cpp:3231-3251` | `Song::errorSummary()` - the text the "LMMS Error report" box used to show - prints `(repeated N times)` for a message that happened more than once |
| `src/core/ControlCommandsProjectFiles.cpp:576-580` | the result schema documents `error_count` beside `errors: [{message, count}]` and said nothing that made "distinct messages" the contract |

The finding's example is exact: five samples missing the same way are five `collectError()`
calls with ONE sentence, so `errors.size()` was 1 while the entry's own `count` was 5. The
test below reproduces that shape with five mixer channels whose effect chains declare more
effects than they carry (the `EffectChain` reader reports it through `Song::collectError`),
which needs no plugin, sample or controller and is deterministic on every platform.

History: the line is not a regression from the ARCH-4 move. It arrived with `errors.size()` in
`src/core/ControlCommandsProject.cpp` and was moved verbatim into
`ControlCommandsProjectFiles.cpp` by `f237526500` ("refactor(control): move project.open beside
the other project-file commands"); `git log -S 'errors.size()'` over the new file finds only
that move.

## The fix

`src/core/ControlCommandsProjectFiles.cpp:672-694` - the loop sums the per-message counts and
inserts the sum:

```cpp
QJsonArray errors;
int errorCount = 0;
QStringList messages = song->errors().keys();
messages.sort();
for (const QString& message : messages)
{
    const int occurrences = song->errors().value(message);
    errorCount += occurrences;
    errors.append(QJsonObject{{QStringLiteral("message"), message},
        {QStringLiteral("count"), occurrences}});
}
result.insert(QStringLiteral("errors"), errors);
result.insert(QStringLiteral("error_count"), errorCount);
result.insert(QStringLiteral("loaded_with_errors"), !errors.isEmpty());
```

and the schema entry at `:576-580` now states the contract in one sentence. Nothing else
changed: no key was renamed or removed (the five missing samples now report `error_count: 5`
with one entry of `count: 5`, so a caller that read the old number as "distinct messages" gets
the number its own entries describe), no command was added, no undo step touched.
`loaded_with_errors` still means "the list is not empty", so it is unchanged for every file.

Why sum and not rename: `error_count` is read by the shipped control-socket tests
(`tests/control-headless-project-open.py:99`, `control-golden-audio.py:369`,
`control-stable-ids-slice2.py:297` and the rest assert `0`), and the only one that compares it
with the list (`control-headless-project-open.py:99`) uses a fixture whose two messages occur
once each, so `sum == len` there. A rename would have broken the wire for no gain; the sum
makes the field agree with its own list.

## Callers and siblings checked

| Site | Finding |
|---|---|
| every other command | `song->errors()` is read in exactly one place in the product: this handler (`grep 'song->errors'` -> `ControlCommandsProjectFiles.cpp:672`, `:677` only). No sibling command reports load errors. |
| `unclaimed_count`, `not_loaded_count` | they stay array lengths (`:710`, `:721`), and their schema comments say so; only `error_count` changed meaning, and its schema comment at `:576-580` now says what it counts. |
| `Song::errorSummary()` / the GUI box | not modified; the report a human sees is unchanged. |
| `project.save`, `project.restore_revision`, `project.get_state` | do not report load errors; unchanged. |
| control commands / snapshot | no command, id, arg schema or result key added or removed; `ControlCommandsSnapshot` passes below. |

## Regression test

`tests/src/core/ProjectOpenLoadErrorsTest.cpp` (new suite; three slots):

| Slot | Path it covers |
|---|---|
| `repeatedLoadErrorsCountOccurrences` | five identical failures -> `errors.size() == 1`, entry `count == 5`, `error_count == 5` |
| `distinctAndRepeatedLoadErrorsAreSummed` | `{4, 7, 4}` declared -> two messages with counts 2 and 1, `error_count == 3` (sum, not length, not max) |
| `aCleanLoadReportsNoErrors` | negative control: `{0, 0}` -> empty list, `error_count == 0`, `loaded_with_errors == false` |

It is its own file because `ProjectOpenIntegrityTest.cpp` measures **544 code lines** with the
suite added (`gates-1.log`: `REGRESSION: new file over 500 lines:
tests/src/core/ProjectOpenIntegrityTest.cpp (544)`) and Gate 7's limit is 500 with TOLERANCE 0.
That first placement is recorded here rather than hidden: `test-1-red.log` and
`test-2-green.log` are its RED/GREEN runs, and `test-only-placement.patch` in the log folder is
the diff that was reverted.

The test is deterministic: no timer, thread, sleep or tolerance. `project.open` is invoked
synchronously through `ControlRegistry::instance()->invoke()`, and the fixture is a fixed XML
document written into a `QTemporaryDir`.

## Commands, with their exit codes (copied from the logs)

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-21.r1/logs`.
Builds: `cmake --build build --target <targets> -j4 > logs/<log> 2>&1; echo EXIT=$?`.
Tests: `cd build/tests && ctest -R <regex> --output-on-failure > logs/<log> 2>&1; echo EXIT=$?`.

| # | Command | Log | EXIT |
|---|---|---|---|
| 1 | `cmake --build build --target ProjectOpenIntegrityTest -j4` (first, in-file placement of the test) | `build-1.log` | 0 |
| 2 | `ctest -R '^ProjectOpenIntegrityTest$'` - RED | `test-1-red.log` | **8** |
| 3 | `cmake --build build --target zene ProjectOpenIntegrityTest -j4` (with the fix) | `build-2.log` | 0 |
| 4 | `ctest -R '^ProjectOpenIntegrityTest$'` - GREEN | `test-2-green.log` | 0 |
| 5 | `ctest -R 'Project'` - family, first pass | `test-3-family.log` | **8** (see "Family" below) |
| 6 | `ctest -R '^(ControlCommandsSnapshot\|ControlGoldenAudio\|ControlHeadlessProjectOpen)$'` | `test-4-controls.log` | **8** (see "Not caused by this fix") |
| 7 | `git diff -- src/core/ControlCommandsProjectFiles.cpp > logs/fix.patch` | `redgreen-1.log` `PATCH_EXIT=0` | 0 |
| 8 | `git apply -R logs/fix.patch` (revert the product change) | `redgreen-1.log` `REVERT_EXIT=0` | 0 |
| 9 | `cmake --build build --target zene ProjectOpenIntegrityTest -j4` | `build-3.log` | 0 |
| 10 | `ctest -R '^ProjectOpenIntegrityTest$'` - RED on the reverted tree | `test-5-reverted.log` | **8** |
| 11 | `ctest -R '^(ControlCommandsSnapshot\|ControlGoldenAudio\|ControlHeadlessProjectOpen)$'` on the reverted tree | `test-6-reverted-controls.log` | **8** - the same two failures, so they are pre-existing |
| 12 | `git apply logs/fix.patch` | `redgreen-1.log` `REAPPLY_EXIT=0` | 0 |
| 13 | `cmake --build build --target zene ProjectOpenIntegrityTest -j4` | `build-4.log` | 0 |
| 14 | `ctest -R '^ProjectOpenIntegrityTest$'` - GREEN again | `test-7-restored.log` | 0 |
| 15 | `cmake --build build --target` 13 `Project*` suites `-j4` | `build-5.log` | 0 |
| 16 | `ctest -R '^(ProjectContainerTest\|...\|ModulationLayerProjectRoundTripTest\|ProjectOpenIntegrityTest\|ControlProjectEvents)$'` | `test-8-family-subset.log` | 0 (15/15) |
| 17 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` - first pass | `gates-1.log` | **1** (`file-length`: the suite's first placement) |
| 18 | `cmake --build build --target ProjectOpenLoadErrorsTest -j4` (target not configured yet) | `build-6.log` | **2** (`No rule to make target`) |
| 19 | `cmake --build build --target rebuild_cache` | `build-7-reconfigure.log` | 0 |
| 20 | `cmake --build build --target ProjectOpenLoadErrorsTest -j4` | `build-8.log` | 0 |
| 21 | `ctest -R '^ProjectOpenLoadErrorsTest$'` - GREEN | `test-9-new-test-green.log` | 0 |
| 22 | the full 4b loop, `redgreen-1.log`: patch / revert / rebuild / test / reapply / rebuild / test | `build-9-red.log`, `test-10-red.log`, `build-10-green.log`, `test-11-green.log` | patch 0, revert 0, build 0, **test RED 8**, reapply 0, build 0, test GREEN 0 |
| 23 | `ctest -R '^(Project...\|ProjectOpenLoadErrorsTest\|ControlProjectEvents)$'` - family, final tree | `test-12-family-final.log` | 0 (16/16) |
| 24 | `feature_check.py` - second pass, before staging | `gates-2.log` | **1** (`fork-sources`, `all-sources-reproduce`: the new file was untracked, so `git ls-files` did not derive it) |
| 25 | `git add <5 explicit paths>` then `feature_check.py` | `final-checks-2.log` / `gates-3.log` | 0, `RESULT: PASS` |

The RED output (`test-10-red.log`) is the finding verbatim:

```
Effect chain: numofeffects declares 4 effect(s), but 0 <effect> element(s) are present; loaded all of them. (repeated 5 times)
FAIL!  : ProjectOpenLoadErrorsTest::repeatedLoadErrorsCountOccurrences() Compared values are not the same
   Actual   (opened.result.value( QStringLiteral( "error_count" ) ).toInt()): 1
   Expected (5)                                                             : 5
...
   Actual   (opened.result.value( QStringLiteral( "error_count" ) ).toInt()): 2
   Expected (3)                                                             : 3
Totals: 3 passed, 2 failed, 0 skipped
```

and the GREEN run of the same binary is `1/1 Test #221: ProjectOpenLoadErrorsTest ... Passed`
(`test-11-green.log`, exit 0).

## Family

`ctest -R 'Project'` matches 27 tests on this box, but 23 of them are **not built** in this
build tree (only `zene` was pre-built), which ctest reports as `Not Run` - not a failure of this
change. I built and ran the thirteen that cover project load/save and the two registered
control-surface ones, plus the new suite: **16/16 passed, exit 0** (`test-12-family-final.log`).
`ControlProjectEvents` (the project group's socket transcript) passes in the same run.

## Not caused by this fix (pre-existing on this tree)

| Test | Failure | Proof it is pre-existing |
|---|---|---|
| `ControlHeadlessProjectOpen` | `the tutorial project loaded without errors; the fixture no longer carries an error ... 'error_count': 0, 'errors': []` - the shipped tutorial's `smooth_inv_saw.ogg` now resolves on this tree, so the fixture asserts a defect that is not there any more | `test-6-reverted-controls.log` - the SAME failure with the product change reverted (exit 8 both ways) |
| `ControlGoldenAudio` | `no audible instrument in this build` / `bundled-Root84-TrancyLoop render: run 0 is AUDIO, not silence FAILED - -inf dBFS` - this build loads no instrument plugin for the fixture (`plugins: 0 file(s) ... 0 scanned`), so the render is silent | `test-6-reverted-controls.log`, same failure without the fix |

`ControlCommandsSnapshot` **passes** in both states (`test-4-controls.log`, `test-6-reverted-controls.log`).

## Registration

- New test `tests/src/core/ProjectOpenLoadErrorsTest.cpp`: in `tests/CMakeLists.txt` (the
  `LMMS_TESTS` list, beside `ProjectOpenIntegrityTest.cpp`) and in `tests/all-sources.txt`
  (`all-sources-reproduce` prints `REPRODUCES`, `gates-3.log`).
- `tests/CMakeLists.txt` is upstream-inherited: its change is recorded in
  `tests/upstream-modifications.txt` with the reason (Gate 7's limit on the sibling file).
- The product file `src/core/ControlCommandsProjectFiles.cpp` was already registered
  (`tests/all-sources.txt:1840`) and is fork-NEW, so Gate 6 needs no ledger line for it.

## Self-check

- **The regression test fails without the product change and passes with it.** Delivered
  artifact: `tests/src/core/ProjectOpenLoadErrorsTest.cpp`. With `git apply -R logs/fix.patch`
  in place (`REVERT_EXIT=0`), `cmake --build build --target zene ProjectOpenLoadErrorsTest -j4`
  (`BUILD_RED_EXIT=0`) and `ctest -R '^ProjectOpenLoadErrorsTest$'` gave **exit 8**, two failed
  slots with `Actual 1 / Expected 5` and `Actual 2 / Expected 3` (`test-10-red.log`); after
  `git apply logs/fix.patch` (`REAPPLY_EXIT=0`) and the same build (`BUILD_GREEN_EXIT=0`) the
  same ctest gave **exit 0**, `100% tests passed out of 1` (`test-11-green.log`). All seven exit
  codes are in `redgreen-1.log`.
- **Determinism.** No wall-clock timing, sleep, thread or tolerance: `project.open` is invoked
  synchronously through the registry, the fixture is a fixed XML string in a `QTemporaryDir`,
  and every assertion is an equality on a JSON scalar.
- **The fix is at the cause and complete.** The only producer of `error_count` is the handler
  that builds it; the sum is taken from the same `song->errors()` the list is built from, so
  the two cannot disagree. Every `song->errors()` reader in the product is in this handler
  (checked by search), and the sibling counters (`unclaimed_count`, `not_loaded_count`) keep
  their own documented meaning.
- **No collateral damage.** No save, load, schema or command changed: the same document loads
  identically, `loaded_with_errors` is unchanged, and the clean-project slot
  (`aCleanLoadReportsNoErrors`) pins that a good file still reports nothing. No limit was
  added, so no caller can be newly rejected.
- **Realtime, undo, commands.** The handler runs on the control thread; no render code, play
  handle, mixer channel or per-period path was touched (the diff is one handler's error
  aggregation and two comments). No control command added or removed, no undo step added or
  merged - `ControlCommandsSnapshot` passes.
- **Registration and gates.** All eight gates PASS with exit 0 (`gates-3.log`), including
  `complexity` and `file-length` ("no new item in your files"): every new function is a few
  lines of straight-line code (CCN well under 10) and the new file measures 207 physical lines
  (`wc -l`), so the 500-line limit reports nothing for it.
- **Platforms.** The test uses `QFile`, `QJsonArray`, `QJsonObject`, `QTemporaryDir` and QtTest
  only - no Qt-6-only API, no `QString::midRef`, no plugin directory variable - so it builds on
  the Qt 5 / MSVC configurations as well. It needs no plugin: the fixture's errors come from the
  core mixer and effect-chain readers.
- **If the verdict were ALREADY-FIXED or FALSE-POSITIVE.** It is FIXED, so this item does not
  apply. The code that made the finding REAL is quoted above with its `file:line`
  (`src/core/ControlCommandsProjectFiles.cpp:680` at base, `src/core/Song.cpp:3216-3220`,
  `include/Song.h:174-177`), and the RED run (`test-10-red.log`) shows the reply's own numbers.
- **What is not verified here.** TSan does not run on this box; nothing in this change is
  concurrent (the handler runs on the control thread and reads a hash the load finished
  filling), so that reasoning is static. `ControlHeadlessProjectOpen` and `ControlGoldenAudio`
  could not be made green - both fail identically without this change and are reported under
  "Not caused by this fix" rather than repaired here.

## Other findings

- `tests/control-headless-project-open.py:89` now fails on this tree because the shipped
  tutorial project no longer carries a load error (`error_count: 0`). Its fixture assumption is
  stale, not this fix; left untouched.
- `ControlGoldenAudio` reports `no audible instrument in this build` (0 plugins scanned) and a
  silent fixture render on this box; unrelated to this fix, left untouched.
- `Song::errorSummary()` writes the count as `(repeated %1 times)` only for values above 1,
  which reads correctly but is not machine-parseable; no caller parses it, so nothing changed.
