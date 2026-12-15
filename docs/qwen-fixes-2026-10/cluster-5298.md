FIXED

5298: FIXED

# Cluster 5298: "A failed acknowledgement removal can mask later crashes"

## Verdict

REAL, and fixed at the cause.

The pre-fix code at `src/core/SafeStart.cpp:380-381` (read with `git show HEAD:src/core/SafeStart.cpp`,
so the numbers are the ones the finding's 291-294 became on this branch) was:

```cpp
const bool wasAcknowledged = pathExists(acknowledgedFile);
if (wasAcknowledged) { QFile::remove(QString::fromStdString(acknowledgedFile)); }
```

`QFile::remove`'s result was discarded and `wasAcknowledged` came from `pathExists()` alone, so
`beginSession()` treated the decision as taken even when the file was still on disk
(`s.safeStart = s.markerWasPresent && !wasAcknowledged`, `src/core/SafeStart.cpp:401`). The launch then
loaded as a NORMAL one (third-party plug-ins enabled), crashed, and left both its own marker and the
acknowledgement behind; the next launch read the same acknowledgement, could not remove it either, and
skipped the safe start again - indefinitely. One crash was therefore answered by a file that could not
be consumed and that hid every later crash.

The contract it broke is written in the header, `include/SafeStart.h:90-92`: "The next launch CONSUMES
it - reads it, deletes it, and loads with third-party plugins enabled - so a second crash cannot be
masked by a decision taken about the first." The module's general rule for every failure is the SAFE
reading (`src/core/SafeStart.cpp:22-26`: a missing, unreadable, corrupt or partly-malformed input must
degrade to "the previous run did not exit cleanly" - which is the SAFE reading).

## The fix

- `consumeAcknowledged()` at `src/core/SafeStart.cpp:278-293`: the acknowledgement counts as consumed
  only when it was found AND the removal really succeeded. A failed removal returns false (not
  acknowledged) and says so on stderr. CCN 3.
- `beginSession()` calls it (`src/core/SafeStart.cpp:394-399`), so `s.safeStart` at `:401` is true when
  the file could not be consumed: that launch runs safe, which is the reading that cannot mask anything.
- The contract text that described the old behaviour is updated in the same commit:
  `include/SafeStart.h:92-95` (only a successful deletion consumes it), `:196-198` (`beginSession`'s
  summary), `:220-223` (`safeStartActive`).

Not changed, by design: a removable acknowledgement is consumed on the launch it was written for, and
that launch is normal (`acknowledgeMakesTheNextLaunchNormal`,
`ControlSuccessPathsTest::safeStartAcknowledgeNeedsTheOffer`, and the recovery half of the new test); a
marker with no acknowledgement still starts safe; an acknowledgement with no marker still does not
(`src/core/SafeStart.cpp:401` keeps `markerWasPresent` as the signal). `endSession()` and `clear()` are
untouched. No control command was added or changed, so `commands_snapshot.json` is untouched.

## Test matrix (written before the edit)

| Path | What it must show | Where |
| --- | --- | --- |
| Normal | A removable acknowledgement is consumed by its launch, which is normal | existing `SafeStartTest::acknowledgeMakesTheNextLaunchNormal`, `ControlSuccessPathsTest::safeStartAcknowledgeNeedsTheOffer`, and the recovery half of the new test |
| Failure | An acknowledgement that cannot be removed is not consumed: the launch runs safe and the file stays | new test, `QVERIFY2(safeStartActive())` at `tests/src/core/SafeStartTest.cpp:665-667` |
| Exhaustion | Every later launch over the unconsumed acknowledgement and the new marker still starts safe (the masking) | new test, the two-launch loop at `:675-680` |
| Reconfiguration | With the obstruction gone the ack is written and consumed again; an unremovable ack with NO marker is not a safe start | new test, `:682-693` and `:695-701` |
| Audio thread | `beginSession()` runs once per process on the main thread (`src/core/main.cpp:1401`, `:1674`); no render/process code is touched, and nothing in the diff allocates, locks, waits or logs on a per-period path | the whole diff is `SafeStart.cpp` + its header + a test |
| Platforms | The test uses only Qt (`QFile`, `QDir`, `QFileInfo`), no POSIX API and no absolute-path assumption; the blocking directory fails `unlink` (EISDIR) on POSIX and `DeleteFile` on Windows, and `rmdir` refuses a non-empty one everywhere | `tests/src/core/SafeStartTest.cpp:651-661` |
| Bounds / caps | No limit is added; `kMaxMarkerBytes` and `kMaxProjectPathBytes` are untouched | `include/SafeStart.h:130-134` unchanged |

## Regression test

`tests/src/core/SafeStartTest.cpp:631-706`, `acknowledgementThatCannotBeRemovedDoesNotMaskLaterCrashes`.
It plants a crashed predecessor's marker, has a safe session accept the offer, then makes the removal
impossible by putting a NON-EMPTY DIRECTORY at the acknowledgement path (`:651-661`). The precondition
`QVERIFY2(!QFile::remove(acknowledgedFile))` is asserted, so the test cannot silently stop reproducing
the failure on a machine that can remove it.

Determinism: no clock, no sleep, no thread, no signal and no race. The obstruction is a filesystem fact
of the test's own making, and the test asserts it before relying on it. Nothing is injected into product
code (there is no test seam to add: the module is a plain C API over files).

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/5298.r1/logs`.

| # | Command | Log | EXIT |
| --- | --- | --- | --- |
| 1 | `cmake --build <wt>/build --target SafeStartTest -j4` | `build-1.log` | 0 |
| 2 | `cd <wt>/build/tests && ctest -R '^SafeStartTest$' --output-on-failure` (test added, product code UNCHANGED: RED) | `test-1-red.log` | **8** |
| 3 | `cmake --build <wt>/build --target SafeStartTest -j4` (after the fix) | `build-2-green.log` | 0 |
| 4 | `cd <wt>/build/tests && ctest -R '^SafeStartTest$' --output-on-failure` (GREEN) | `test-2-green.log` | **0** |
| 5 | `cd <wt>/build/tests && ./SafeStartTest acknowledgementThatCannotBeRemovedDoesNotMaskLaterCrashes` | `test-3-single-green.log` | **0** |
| 6 | `cmake --build <wt>/build --target zene ControlSuccessPathsTest SafeStartLoadPathTest PluginQuarantineMenuTest -j4` (every includer of `include/SafeStart.h`) | `build-3-includers.log` | 0 |
| 7 | `cd <wt>/build/tests && ctest -R 'SafeStart' --output-on-failure` (the family) | `test-4-family.log` | **0** |
| 8 | `cd <wt>/build/tests && ctest -R '^(ControlSuccessPathsTest|PluginQuarantineMenuTest)$' --output-on-failure` | `test-5-includers.log` | **8** (3 pre-existing environment failures, see below) |
| 9 | `cd <wt> && git diff -- src/core/SafeStart.cpp include/SafeStart.h > .../fix.patch` | `fix.patch` (81 lines) | 0 |
| 10 | `cd <wt> && git apply -R .../fix.patch` | `4b-1-reverse.log` | **0** |
| 11 | `cmake --build <wt>/build --target SafeStartTest ControlSuccessPathsTest -j4` | `build-4b-red.log` | 0 |
| 12 | `cd <wt>/build/tests && ctest -R '^(SafeStartTest|ControlSuccessPathsTest)$' --output-on-failure` (product code reverted: RED again) | `test-6-4b-reverted.log` | **8** |
| 13 | `cd <wt> && git apply .../fix.patch` | `4b-2-reapply.log` | **0** |
| 14 | `cmake --build <wt>/build --target zene SafeStartTest SafeStartLoadPathTest -j4` | `build-4b-green.log` | 0 |
| 15 | `cd <wt>/build/tests && ctest -R 'SafeStart' --output-on-failure` (GREEN again) | `test-7-4b-restored.log` | **0** |

The exact failing lines, quoted from the logs:

- `test-1-red.log`: `FAIL!  : SafeStartTest::acknowledgementThatCannotBeRemovedDoesNotMaskLaterCrashes()
  'safeStartActive()' returned FALSE. (an acknowledgement that could not be removed must not suppress
  the safe start)` at `SafeStartTest.cpp(666)`, `Totals: 20 passed, 1 failed`, `EXIT=8`.
- `test-6-4b-reverted.log` (the same run with `fix.patch` reversed, so the product files are the ones
  HEAD had): the identical failure, `Totals: 20 passed, 1 failed`, `EXIT=8`.
- `test-2-green.log` / `test-7-4b-restored.log`: `100% tests passed out of 2`, `EXIT=0`.
- `test-3-single-green.log`: `PASS : SafeStartTest::acknowledgementThatCannotBeRemovedDoesNotMaskLaterCrashes()`,
  `EXIT=0`, with four `safe-start: the acknowledgement at ... cannot be removed, so this session runs
  safe and the next launch tries again` warnings - one per launch that hit the obstruction.

Step 8's three failures are the sandbox, not the fix: `$HOME/.cache` and `$HOME/Documents` are
read-only here (`touch /home/kruzzzzy/.cache/probe-5298` -> "Read-only file system"), so
`controller.template_save`, `QDir().mkpath(cacheLocation)` and `QDir().mkpath(templateDir)` fail. Run 12
shows the same three failures with the product change REVERTED, and the safe-start case in that file
(`safeStartAcknowledgeNeedsTheOffer`) passes in both runs.

## Re-verification in a second session (22:01-22:07 UTC, logs `r2-*` and `r3-*`)

The RED/GREEN pair above was produced in the session that wrote the fix. A later session re-ran the
whole proof from the committed tree (`git status` clean, `HEAD` = the fix commit) without trusting the
earlier result. Every log is in
`/home/kruzzzzy/.config/kads/zene/state/runs/5298.r1/logs`.

| # | Command | Log | EXIT |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target zene SafeStartTest -j4` | `r2-build-1-baseline.log` | 0 |
| 2 | `cd build/tests && ctest -R 'SafeStart' --output-on-failure` (baseline, fix in place) | `r2-test-1-baseline.log` | **0** (2/2) |
| 3 | `git apply -R .../logs/fix.patch` (product code reverted) | `r2-4b-1-reverse.log` | 0 |
| 4 | `cmake --build build --target SafeStartTest -j4` | `r2-build-2-red.log` | 0 |
| 5 | `cd build/tests && ctest -R '^SafeStartTest$' --output-on-failure` (RED) | `r2-test-2-red.log` | **8** |
| 6 | `git apply .../logs/fix.patch` (restored) | `r2-4b-2-reapply.log` | 0 |
| 7 | `cmake --build build --target zene SafeStartTest SafeStartLoadPathTest ControlSuccessPathsTest PluginQuarantineMenuTest -j4` | `r2-build-3-green.log` | 0 |
| 8 | `cd build/tests && ctest -R '^SafeStartTest$' --output-on-failure` (GREEN) | `r2-test-3-green.log` | **0** |
| 9 | `cd build/tests && ./SafeStartTest acknowledgementThatCannotBeRemovedDoesNotMaskLaterCrashes` | `r2-test-4-single.log` | **0** |
| 10 | `cd build/tests && ctest -R 'SafeStart' --output-on-failure` | `r2-test-5-family.log` | **0** (2/2) |
| 11 | `cd build/tests && ctest -R '^(ControlSuccessPathsTest\|PluginQuarantineMenuTest)$' --output-on-failure` | `r2-test-6-includers.log` | **8** (3 sandbox failures, see below) |

The RED run's exact line, quoted from `r2-test-2-red.log`:

```
FAIL!  : SafeStartTest::acknowledgementThatCannotBeRemovedDoesNotMaskLaterCrashes() 'safeStartActive()' returned FALSE. (an acknowledgement that could not be removed must not suppress the safe start)
Totals: 20 passed, 1 failed, 0 skipped, 0 blacklisted, 443ms
0% tests passed, 1 tests failed out of 1
```

With the fix restored (`r2-test-3-green.log`, `r2-test-4-single.log`): `100% tests passed out of 1`,
`PASS : SafeStartTest::acknowledgementThatCannotBeRemovedDoesNotMaskLaterCrashes()`,
`Totals: 3 passed, 0 failed`, both `EXIT=0`, with four `safe-start: the acknowledgement at ... cannot be
removed, so this session runs safe and the next launch tries again` warnings - one per launch that hit
the obstruction.

Step 11's three failures are the sandbox, checked directly in that session: `ControlSuccessPathsTest`
fails `controllerFeedbackTakeoverAndTemplates`, `failedBuiltInDocumentKeepsCurrentSession` and
`failedBuiltInDocumentSaveKeepsCurrentSession` because `$HOME/.cache` and `$HOME/Documents` are
read-only (`touch /home/kruzzzzy/.cache/probe-5298` -> `Read-only file system`, `EXIT=1`;
`mkdir -p /home/kruzzzzy/Documents/probe-5298` -> `Read-only file system`, `EXIT=1`), while
`PluginQuarantineMenuTest` passes and so does `ControlSuccessPathsTest`'s safe-start case.

After that run the worktree was found reverted again; it was restored with `git apply fix.patch`
(`EXIT=0`) and the green result and the gates were re-run on the restored tree:

| # | Command | Log | EXIT |
| --- | --- | --- | --- |
| 12 | `cmake --build build --target zene SafeStartTest -j4` | `r3-build-1-green.log` | 0 |
| 13 | `cd build/tests && ctest -R '^SafeStartTest$' --output-on-failure` | `r3-test-1-green.log` | **0** |
| 14 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt>` | `r3-gate-feature-check.log` | **0** |

## Gates

| Command | Result |
| --- | --- |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt>` | `EXIT=0`, `RESULT: PASS`; fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures all PASS, complexity and file-length "no new item in your files" (`gate-feature-check.log`; re-run on the restored tree in `r3-gate-feature-check.log`, same table, `EXIT=0`) |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <wt> 5298` | `EXIT=0`, `RESULT: PASS - submit`; commits on the branch, working tree clean, report, tests added or changed and gates all PASS, no FAIL left (`submit-check.log`). The pre-commit dry run (`submit-check-dry.log`, `EXIT=1`) failed only on "nothing committed since the base", "working tree clean", "report ... missing", "report has a Self-check section" and "tests added or changed" - all of which the commit creates |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  RED without the fix: `ctest -R '^SafeStartTest$'` `EXIT=8` twice - once test-first (`test-1-red.log`,
  the product files still at HEAD) and once after `git apply -R fix.patch` + rebuild
  (`test-6-4b-reverted.log`). GREEN with it: `EXIT=0` in `test-2-green.log`, `test-3-single-green.log`
  and `test-7-4b-restored.log`. All four logs are quoted above. A second session reproduced the pair from
  the committed tree, reversing and re-applying the same `fix.patch`: RED `EXIT=8`
  (`r2-test-2-red.log`), GREEN `EXIT=0` (`r2-test-3-green.log`, `r2-test-4-single.log`,
  `r2-test-5-family.log`, `r3-test-1-green.log`).
- **The test is deterministic (seam or injected values).** No wall clock, sleep, thread or signal is
  used, and no product seam had to be added: the failure is produced by a non-empty directory at the
  acknowledgement path (`tests/src/core/SafeStartTest.cpp:651-661`), which the test asserts
  (`!QFile::remove(...)` at `:660-661`) before depending on it, and every launch is a plain
  `beginSession()` call in the test's own process - the same in-process "next launch" model the existing
  acknowledgement tests use.
- **The fix is at the cause and complete: every caller and sibling checked.**
  `beginSession()`'s only production callers are `src/core/main.cpp:1401` and `:1674` (main thread,
  startup, before any project loads); the signature is unchanged. The siblings of the removal were
  checked: `endSession()` (`src/core/SafeStart.cpp:419-428`, the removals at `:425-426`) and `clear()`
  (`:549-554`, the removals at `:553-554`) also ignore
  `QFile::remove`'s result, but neither can MASK a crash - a marker left by `endSession` only makes the
  next launch safe, and `safestart.clear`'s handler re-checks the disk before it reports success
  (`src/core/ControlCommandsSafeStartEdit.cpp:161-177`, proved by
  `SafeStartTest::clearRefusesWhenTheMarkerCannotActuallyBeRemoved`). With this fix an orphaned
  acknowledgement is harmless in every path: it is only ever treated as consumed when it is gone.
  `acknowledged()` still means "the file is on disk" and is unchanged.
- **No collateral damage.** No save format, project loader, limit or command surface is touched, so old
  projects load exactly as before. The narrower new rule cannot over-trigger: with no marker the launch
  is still not safe (`src/core/SafeStart.cpp:401`), which the new test asserts at `:700-701`. The
  existing acknowledgement tests (`acknowledgeMakesTheNextLaunchNormal`,
  `safeStartAcknowledgeNeedsTheOffer`, `normalSessionCannotAcknowledgeAFutureCrash`) and the whole
  `-R SafeStart` family pass.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED and the pre-fix code
  is quoted at the top of this report (`git show HEAD:src/core/SafeStart.cpp`, lines 380-381).

## Other findings (not fixed here)

- The worktree was mutated from outside this job while it ran: `include/SafeStart.h` and
  `src/core/SafeStart.cpp` were reverted to pre-fix content at `22:05:39` and `22:08:39 UTC` (same
  `mtime` on both, each time after a green run and while no command here wrote to `src/` or `include/`),
  restored again at `22:09:13`, and the branch itself was moved back by `git reset` to `422315d2fb` at
  `22:09:50` (`git reflog`: `reset: moving to 422315d2fb...`). No visible process has this worktree as
  its cwd (`/proc/*/cwd` scan shows only this session's runtime), so the actor is above this container -
  most likely a second live session on the same `kads-5298` worktree running its own reverse/apply step
  and a closing reset. The committed fix (`c491ba9e`) was never affected; only the working tree and, for
  that reset, a docs-only commit of this session's re-verification were. Each flip was caught by the
  pre-submit check's "working tree clean" row and re-verified. Do not run two sessions on one worktree.
- `src/core/SafeStart.cpp:425-426` (`endSession`) and `:553-554` (`clear`) ignore `QFile::remove`'s
  result as well. Neither masks a later crash (see the self-check), and `safestart.clear`'s handler
  checks the disk, so they are left alone to keep this diff at the cause.
- `safestart.get_state`'s `offer.accepted` is `acknowledged()` - the file's presence - so in a session
  that could not consume the acknowledgement it reports `accepted: true` together with `made: true`.
  That is honest about the disk, but a caller could read it as "the decision was taken". Changing it
  would move the command surface, which this bug fix must not do.
- `SafeStartTest::clearRefusesWhenTheMarkerCannotActuallyBeRemoved` QSKIPs when the uid can unlink from a
  read-only directory (root), which is why the new test uses a non-empty directory instead.
- In THIS sandbox `ControlSuccessPathsTest` fails three unrelated cases because `$HOME/.cache` and
  `$HOME/Documents` are read-only; the same three fail with the fix reverted (`test-6-4b-reverted.log`).
