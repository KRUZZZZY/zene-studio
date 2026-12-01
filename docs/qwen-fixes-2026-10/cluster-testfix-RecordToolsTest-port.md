ALREADY-FIXED

# cluster testfix-RecordToolsTest-port — `RecordToolsTest` fails on the train branch

The finding is one line: "Port: train: test RecordToolsTest fails on the train branch". This branch
already carries the repair, from the train's own repair commit 34b5e30a24, and the failure it fixes
still reproduces here today when that repair is reversed. No product code is changed by this report:
the defect was in two test fixtures, and the product behaviour they asserted against is the intended
contract.

## The two cases that failed, and what they failed on

Reverse-applying only the two test hunks of 34b5e30a24 and rebuilding gives the historical failure
verbatim (`logs/test-4-reverted.log`, ctest `EXIT=8`):

```
FAIL!  : RecordToolsTest::theTapTableAtomicsAreAlwaysLockFree() Compared values are not the same
   Actual   (channel.source) : 0
   Expected (Source::Channel): 2
   Loc: [../../tests/src/core/RecordToolsTestParts2.h(129)]
FAIL!  : RecordToolsTest::theRemainingRecordTime() 'left.ok' returned FALSE. (cannot measure the volume holding '/home/kruzzzzy/Documents/Zene Studio')
   Loc: [../../tests/src/core/RecordToolsTestParts1.h(340)]
Totals: 27 passed, 2 failed, 0 skipped, 0 blacklisted, 217ms
```

The trigger is still live on this host in this session — the directory the old fixture asked about does
not exist:

```
$ ls -ld "/home/kruzzzzy/Documents/Zene Studio"
ls: cannot access '/home/kruzzzzy/Documents/Zene Studio': No such file or directory
```

## Why the product is right and the fixtures were the defect

- `src/core/ControlCommandsRecordTools.cpp:178` — `remaining()` measures the volume holding the
  recovery file's directory, and `:188-192` refuses a place whose volume cannot be measured
  (`cannot measure the volume holding '%1'`) instead of answering a made-up number. That refusal is
  the intended contract; the test, not the command, had to supply an existing directory.
- `src/core/RecorderTaps.cpp:107-116` — `channelExists()` walks the mixer's channels;
  `:123` stores `Tap{}` (the input) for a `Source::Channel` tap naming an id that no mixer channel has.
  A tap on channel `7` with no channel `7` must therefore read back as the input, which is exactly what
  the old fixture asserted against.

## Where the repair lives on this branch

Commit `34b5e30a24` (2026-11-28 21:49:01 +0000, "fix(train-repair): Make RecordToolsTest use a real
mixer channel and an existing recovery directory, preserving tap and recording-time assertions.",
cherry-pick of `64a23775b8`, note `docs/qwen-fixes-2026-10/train-56-record-tools.md`) is an ancestor of
HEAD (`git merge-base --is-ancestor 34b5e30a24 HEAD` → `EXIT=0`).

- `tests/src/core/RecordToolsTestParts1.h:339-344` — `theRemainingRecordTime` now makes a
  `QTemporaryDir recovery`, points `ConfigManager::inst()` at it and restores the previous working
  directory with a `qScopeGuard`; `:349` asserts the answer names that directory. The command is asked
  about a place that exists on any host.
- `tests/src/core/RecordToolsTestParts2.h:117-122` — `theTapTableAtomicsAreAlwaysLockFree` creates a
  real mixer channel (`createChannel()`, then its `id()`) and deletes it in the guard; `:133`/`:135` set
  and compare that id instead of the nonexistent `7`.
- `tests/fork-sources.txt` registered both fixtures with the reason in that same commit.

## Test matrix

| Path | Case | Coverage |
| --- | --- | --- |
| normal | `record.remaining` with an existing recovery directory answers `ok`, `seconds >= 0`, `armed_routes 0`, and `directory` naming it | `RecordToolsTest::theRemainingRecordTime` (Parts1.h:338-350) |
| failure | a place whose volume cannot be measured is refused, not invented | exercised by the reversed run above (`test-4-reverted.log`); contract at `ControlCommandsRecordTools.cpp:188-192` |
| exhaustion | free bytes divided by the writing rate, one budget per filesystem identity, shared by routes on one volume | `armedRoutesOnOneVolumeShareItsFreeSpace`, `armedRoutesOnIndependentMountsDoNotShare`, `theBudgetKeyIsTheFilesystemIdentity` (Parts2.h) |
| reconfiguration | arming/disarming routes moves the measured directory; the fixture's `ConfigManager` change is restored | `theRemainingTimeMeasuresWhereTheArmedRoutesWrite`; the `qScopeGuard` at Parts1.h:343 |
| audio thread | the tap table is one always-lock-free word; no allocation, lock or log added | `theTapTableAtomicsAreAlwaysLockFree`, `static_assert` at `RecorderTaps.cpp:50-53` |
| supported platforms | fixture uses `QTemporaryDir` + `ConfigManager` only; the two-mount-point case keeps its inherited `QSKIP` guards for hosts without a user mount namespace | `logs/test-5-green.log` (Qt 6.12.0, GCC 16.2.1) |

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/testfix-RecordToolsTest-port.r2/logs`.
Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-testfix-RecordToolsTest-port`.
Every run below was made on base commit `697aa92bb98ff55d0cd035b017d194a5d645b235`; this report and its
`tests/fork-sources.txt` line are committed on top of it and change no source.

| # | Command | Exit | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target zene RecordToolsTest RecordToolsNoEngineTest -j4` | 0 | `build-2.log` |
| 2 | `ctest -R '^RecordToolsTest$' --output-on-failure` (from `build/tests`) | 0 | `test-1.log` |
| 3 | `./RecordToolsTest` (from `build/tests`) — `Totals: 29 passed, 0 failed` | 0 | `test-2-direct.log` |
| 4 | `ctest -R 'RecordTools' --output-on-failure` (from `build/tests`) — 2/2 passed | 0 | `test-3-baseline.log` |
| 5 | `git diff 34b5e30a24^ 34b5e30a24 -- tests/src/core/RecordToolsTestParts1.h tests/src/core/RecordToolsTestParts2.h > .../already-fixed-revert.patch` | 0 | — |
| 6 | `git apply -R .../already-fixed-revert.patch` | 0 | — |
| 7 | `cmake --build build --target RecordToolsTest -j4` | 0 | `build-3-reverted.log` |
| 8 | `ctest -R '^RecordToolsTest$' --output-on-failure` (from `build/tests`) — `27 passed, 2 failed` | 8 | `test-4-reverted.log` |
| 9 | `git apply .../already-fixed-revert.patch` (restore the repair) | 0 | — |
| 10 | `cmake --build build --target zene RecordToolsTest RecordToolsNoEngineTest -j4` | 0 | `build-4-restored.log` |
| 11 | `ctest -R 'RecordTools' --output-on-failure` (from `build/tests`) — 2/2 passed | 0 | `test-5-green.log` |
| 12 | `git status --short` — no output | 0 | — |

Steps 5-9 are the red/green demonstration for an already-fixed report: the same test file, the same
binary tree and the same host fail on the two cases when the repair's fixture hunks are reversed and
pass when they are put back.

## Self-check

`submit_check.py` (run after every commit of this report — `logs/submit-check-1.log`, `-2.log` and
`-3.log`, the last one after the final commit — `RESULT: PASS - submit`, `EXIT=0` each time)
asked five questions. One answer each:

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   This closure has no product change — the verdict is ALREADY-FIXED, so the revertable change is the
   train repair. With `34b5e30a24`'s two fixture hunks reversed (`git apply -R .../already-fixed-revert.patch`,
   `EXIT=0`) and rebuilt (`build-3-reverted.log`, `EXIT=0`), `ctest -R '^RecordToolsTest$'` is
   `EXIT=8` with `Totals: 27 passed, 2 failed` (`test-4-reverted.log`). Re-applied (`git apply`,
   `EXIT=0`), rebuilt (`build-4-restored.log`, `EXIT=0`), `ctest -R 'RecordTools'` is `EXIT=0` with
   2/2 passed (`test-5-green.log`). The failing cases are the existing
   `theRemainingRecordTime` and `theTapTableAtomicsAreAlwaysLockFree`; no new test was written because
   the tree already carries both repairs and their assertions.
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** The repaired cases inject
   their inputs: `theRemainingRecordTime` supplies the directory it asks about
   (`QTemporaryDir recovery` + `ConfigManager::setWorkingDir`, `RecordToolsTestParts1.h:339-344`) and
   compares the reply against that same value (`:349`); `theTapTableAtomicsAreAlwaysLockFree` takes the
   channel id from the mixer it just created (`RecordToolsTestParts2.h:117-122`) and compares against
   that id (`:133-135`); `armedRoutesOnOneVolumeShareItsFreeSpace` computes its expected seconds from
   the reply's own `free_bytes`, so no sampling of the disk needs to be stable. There is no sleep, no
   wall-clock read and no thread in any of these paths — `recordertaps` is read and written on the
   calling thread and published at a period boundary (`RecorderTaps.cpp:152`).
3. **"The fix is at the cause and complete: every caller and sibling checked."** Two causes, two
   repairs, both already in the tree. Siblings checked: every other record fixture supplies its own
   `QTemporaryDir` (`theRemainingTimeMeasuresWhereTheArmedRoutesWrite`,
   `armedRoutesOnOneVolumeShareItsFreeSpace`, `armedRoutesOnIndependentMountsDoNotShare`,
   `armedRoutesOnSameFilesystemCoalesce`, `armedRoutesOnOneFilesystemUnderTwoMountPointsShareItsFreeSpace`),
   so none of them depends on the configured working directory; and the tap table's other consumer,
   `aRouteTakesTheMasterOrAChannel`, takes its id from `Engine::mixer()->mixerChannel(0)->id()`
   (`RecordToolsTestParts1.h:330`), the same live-id rule. The product side was left alone in both
   places, and the deliberate behaviour is quoted below.
4. **"No collateral damage: old projects and saved data still load as before, and no limit hits other
   callers."** No product file changed in this closure — the only diff against the base is this report
   and its `tests/fork-sources.txt` line — so no saved project, wire reply, limit or check moved. The
   full suite still reports `Totals: 29 passed, 0 failed, 0 skipped` (`test-2-direct.log`) and
   `RecordToolsNoEngineTest` still passes (`test-3-baseline.log`, `test-5-green.log`).
5. **"If your verdict is ALREADY-FIXED: the code (file:line) or the intended contract that shows it."**
   `tests/src/core/RecordToolsTestParts1.h:339-349` and `tests/src/core/RecordToolsTestParts2.h:117-135`
   hold the repairs; commit `34b5e30a24` that introduced them is an ancestor of HEAD
   (`git merge-base --is-ancestor 34b5e30a24 HEAD` → `EXIT=0`). The contract the old assertions had
   wrong is `src/core/ControlCommandsRecordTools.cpp:188-192` (an unmeasurable volume is refused, not
   guessed) and `src/core/RecorderTaps.cpp:123` (a channel tap naming no live channel is stored as the
   input).

Remaining notes:

- **Verdict evidence.** The failure is real and reproduced in this session (`test-4-reverted.log`: two
  `FAIL!` lines, `Totals: 27 passed, 2 failed`, ctest `EXIT=8`). It does not reproduce on this branch
  because `34b5e30a24` is already an ancestor of HEAD and both fixtures were repaired there.
- **Realtime, undo, commands?** Nothing changed, so nothing new runs on the audio thread and no control
  command was added (the `ControlCommandsSnapshot` canary is untouched).
- **Registration and gates?** This report is registered in `tests/fork-sources.txt`.
  `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` printed every row PASS and
  `RESULT: PASS`, unpiped `EXIT=0` (`logs/gates-1.log`):

  ```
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
- **Environment note.** `QT_QPA_PLATFORM=offscreen` was already set; `LMMS_PLUGIN_DIR` was not set.

## Other findings

- `tests/src/core/RecordToolsTestParts2.h` (`armedRoutesOnIndependentMountsDoNotShare`,
  `armedRoutesOnSameFilesystemCoalesce`) carries inherited `QSKIP` guards for hosts without two
  independent mounts. They are pre-existing and not mine; the case skips nothing on this host (the run
  reports `0 skipped`).
- The suite prints `QWARN : QObject::connect: No such slot lmms::SampleClip::updateLength()` on several
  comp cases. Cosmetic and pre-existing; it does not fail anything.
- Earlier lanes recorded the same environmental `theRemainingRecordTime` failure
  (`docs/qwen-fixes-2026-10/cluster-5246.md`, `cluster-4736.md`); with `34b5e30a24` on the train those
  notes are stale.
