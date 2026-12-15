FIXED

## Decision: REAL

`lmms::safestart::clear()` (`src/core/SafeStart.cpp:549`, `:527` when the finding was filed) called
`QFile::remove()` twice and ignored both results, then lifted the in-memory decision
unconditionally: `markerWasPresent = false`, `safeStart = false`, `skipEnabled = true`. When the
marker cannot be unlinked (a read-only working directory, a path something else holds) the marker
stays on disk, so the next launch reads it and starts safe again - while THIS session has already
left safe-start mode and loads the third-party instances that killed the previous run. The header
promised the opposite ("Clear the marker now ... so the next launch is a normal one",
`include/SafeStart.h:284-287`).

The command layer stopped lying about it in an earlier batch - `safestart.clear` reads both paths
back and returns a typed `Busy` refusal (cluster 4879,
`docs/bunny-fixes-2026-10-05/cmds2/batch-11.md:153-181`,
`src/core/ControlCommandsSafeStartEdit.cpp:135-164`) - but that read-back never undid the engine's
in-memory change, and the engine's own callers had no way to see the failure. The engine half was
still real.

## Fix

- `src/core/SafeStart.cpp:549` - `clear()` removes both files best-effort and then READS THE DISK
  BACK (`:559`), the only test that separates "already absent" from "removal failed"
  (`QFile::remove()` returns false for both). When either path is still there it logs (`:568`),
  returns false and changes NOTHING: this session stays the safe one and the skip switch keeps the
  value the operator gave it. Only a clear that really removed both files lifts the decision
  (`:576-579`). This is the reading `consumeAcknowledged()` already takes (`:286-293`) for a
  removal it cannot complete.
- `include/SafeStart.h:288-294` - declares `bool clear()` and states the contract: true only when
  both files are really gone, false means nothing changed and the next launch is still a safe one.
- `src/core/ControlCommandsSafeStartEdit.cpp:149-164` - the handler now uses the engine's answer
  (`if (!clear())`) instead of inferring failure from the read-back alone; the read-back only names
  what is left on disk. No result key, param, id, schema or reversibility row changed, so
  `tools/mcp-zene-control/zene_control/commands_snapshot.json` and
  `src/core/ControlReversibilityTableSafeStart.cpp` are untouched.
- Success means BOTH files are gone, which is exactly the rule `safestart.clear` already applied by
  reading both paths back, so the two layers agree. A partial removal (marker gone, acknowledgement
  left) therefore keeps the session in safe-start mode although that next launch would be normal:
  that is the conservative reading, it is the behaviour the command has always reported as a
  failure, and the operator can still load plugins now with `safestart.set_skip false`.

Callers and siblings checked:

- `clear()`'s only non-test caller is `safeStartHandleClear()` (fff `grep`: one match for the
  unqualified call, one for `safestart::clear` - both in that file); it is updated above.
- `endSession()` (`src/core/SafeStart.cpp:419`) still ignores its removal results ON PURPOSE and is
  not changed here: its failure direction is the safe one (a spurious safe start next launch, never
  a false "the next launch is normal"), and it runs on process exit, where no caller can act on a
  return value. Changing it is outside this finding.
- `acknowledge()` / `consumeAcknowledged()` already read their write/removal effects back.
- No audio-path, undo or command-registration change: `clear()` is GUI/control-thread only, its
  one caller is a command handler, and no command was added.

## Test

`tests/src/core/SafeStartTest.cpp:890`
`SafeStartTest::clearThatCannotRemoveTheMarkerChangesNothing`, in the existing `SafeStartTest`
target (`tests/CMakeLists.txt:446`), so no new file or registration is needed. The file is an
inherited test that the branch already modifies; the new reason is appended to
`tests/upstream-modifications.txt`.

| path | case |
| --- | --- |
| normal | a clear that can unlink both files removes them, leaves safe-start mode and re-arms the switch (`:944-948`); the pre-existing `acknowledgeMakesTheNextLaunchNormal` and `clearingSafeStartDoesNotRewritePreviousRunHistory` keep passing |
| failure | the marker path is a NON-EMPTY DIRECTORY (unlink EISDIR, rmdir ENOTEMPTY - the injection the acknowledgement case above already uses): `clear()` must leave the marker, the safe-start decision, the switch and the predicate exactly as they were (`:920-931`) |
| exhaustion | a second failed clear must not drift either, and must not re-arm a switch the operator turned off (`:934-939`) |
| reconfiguration | obstruction removed: the verb works again and both files go (`:943-948`) |
| recovery | `endSession()` still leaves nothing of ours behind; the working directory ends empty (`:950-952`) |
| audio thread | not applicable: `clear()` is reachable only from one control command handler; the fix adds a `QFileInfo` existence read beside the removals the same function already performed |
| platforms | Qt-only API already included (`QFile`/`QFileInfo`/`QDir`); no POSIX-guarded code, no `#ifdef`, and the case never skips |

The obstruction is a non-empty directory, which no uid can unlink, so the case is deterministic on
every machine (no read-only-permission assumption, no root skip, no sleep, no clock).

## Red / green (4b)

Product patch = `include/SafeStart.h`, `src/core/SafeStart.cpp`,
`src/core/ControlCommandsSafeStartEdit.cpp`; the test file is NOT in the patch. The cycle below is
the final one, run against the exact patch this commit carries (`logs/fix.patch`).

    cmake --build build --target SafeStartTest -j4                              EXIT=0   logs/build-1.log
    cd build/tests && ctest -R '^SafeStartTest$' --output-on-failure           EXIT=8   logs/test-2-red.log
      FAIL!  : SafeStartTest::clearThatCannotRemoveTheMarkerChangesNothing() 'safeStartActive()'
      returned FALSE. (a clear that removed nothing must not leave safe-start mode in this session)
         Loc: [../../tests/src/core/SafeStartTest.cpp(926)]
      Totals: 21 passed, 1 failed, 0 skipped, 0 blacklisted

    cmake --build build --target zene SafeStartTest SafeStartLoadPathTest
        ControlSuccessPathsTest PluginQuarantineMenuTest -j4                    EXIT=0   logs/build-2.log
    cd build/tests && ctest -R '^SafeStartTest$' --output-on-failure            EXIT=0   logs/test-3-green.log

    git diff -- include/SafeStart.h src/core/SafeStart.cpp \
        src/core/ControlCommandsSafeStartEdit.cpp > logs/fix.patch              EXIT=0
    git apply --check -R logs/fix.patch                                         EXIT=0
    git apply -R logs/fix.patch                                                 EXIT=0
    cmake --build build --target SafeStartTest -j4                              EXIT=0   logs/build-7-reverted.log
    cd build/tests && ctest -R '^SafeStartTest$' --output-on-failure            EXIT=8   logs/test-9-reverted-final.log
      FAIL!  : SafeStartTest::clearThatCannotRemoveTheMarkerChangesNothing() 'safeStartActive()'
      returned FALSE. (a clear that removed nothing must not leave safe-start mode in this session)
         Loc: [../../tests/src/core/SafeStartTest.cpp(926)]
      Totals: 21 passed, 1 failed, 0 skipped, 0 blacklisted
    git apply logs/fix.patch                                                    EXIT=0
    cmake --build build --target zene SafeStartTest -j4                         EXIT=0   logs/build-8-restored.log
    cd build/tests && ctest -R '^SafeStartTest$' -V                             EXIT=0   logs/test-10-restored-final.log
      124: Totals: 22 passed, 0 failed, 0 skipped, 0 blacklisted

An earlier cycle of the same reversal also rebuilt and ran `ControlSuccessPathsTest` with the fix
reverted, to check that its failures are not mine:

    cmake --build build --target zene SafeStartTest ControlSuccessPathsTest -j4 EXIT=0   logs/build-5-reversed.log
    cd build/tests && ctest -R '^(SafeStartTest|ControlSuccessPathsTest)$' \
        --output-on-failure                                                     EXIT=8   logs/test-6-reverted.log
      (SafeStartTest fails at :926 as above; ControlSuccessPathsTest shows the same three filesystem
      failures as with the fix - see Other findings: pre-existing and environmental)

Family, with the fix in place (built the three binaries that had never been built in this tree):

    cmake --build build --target ControlSurfaceReferenceTest CommandPaletteTest CommandFormTest -j4
                                                                                EXIT=0   logs/build-3.log
    cd build/tests && ctest -R '^(SafeStartTest|SafeStartLoadPathTest|ControlSuccessPathsTest|PluginQuarantineMenuTest|ControlSurfaceReferenceTest|CommandFormTest|CommandPaletteTest)$' --output-on-failure
                                                                                EXIT=8   logs/test-5-family.log
      6/7 passed: ControlSurfaceReferenceTest, SafeStartTest, SafeStartLoadPathTest,
      PluginQuarantineMenuTest, CommandPaletteTest, CommandFormTest
      1/7 failed: ControlSuccessPathsTest - three cases that fail on a filesystem path under
      ~/Documents/Zene Studio in this container, identical with the fix reverted (logs/test-6-reverted.log)

## Gates

    FEATURE_CHECK_LOG_DIR=.../logs/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
      PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace
      PASS no-tautology / doc-figures / complexity / file-length
      RESULT: PASS                                                              EXIT=0   logs/gates-1.log

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `git apply -R logs/fix.patch` EXIT=0, `cmake --build build --target SafeStartTest -j4` EXIT=0,
  `ctest -R '^SafeStartTest$' --output-on-failure` EXIT=8 with
  `clearThatCannotRemoveTheMarkerChangesNothing` failing at `SafeStartTest.cpp(926)`
  (`safeStartActive()` returned FALSE; `logs/test-9-reverted-final.log`). Restored:
  `git apply logs/fix.patch` EXIT=0, rebuild EXIT=0, `ctest -R '^SafeStartTest$' -V` EXIT=0
  (22 passed, 0 failed, 0 skipped; `logs/test-10-restored-final.log`).
- **The test is deterministic.** The failure condition is a non-empty directory planted at the
  marker path: `unlink()` returns EISDIR and `rmdir()` returns ENOTEMPTY for every uid and on every
  supported platform, so nothing depends on permissions, clock, randomness, sleeps or scheduling.
  The same injection is already used by `acknowledgementThatCannotBeRemovedDoesNotMaskLaterCrashes`.
- **The fix is at the cause and complete.** `src/core/SafeStart.cpp:549` no longer claims success it
  did not get: the disk is the answer, state moves only on a real removal, and the bool is what the
  one caller (`src/core/ControlCommandsSafeStartEdit.cpp:155`) acts on. Siblings: `endSession()`
  (deliberately unchanged, safe-direction failure, exit path), `acknowledge()` (unchanged, its
  handler already reads the file back), `consumeAcknowledged()` (already checked its removal, and
  is the pattern this fix follows). Callers of the changed header: `zene`, `SafeStartTest`,
  `SafeStartLoadPathTest`, `ControlSuccessPathsTest`, `PluginQuarantineMenuTest` - all rebuilt in
  `logs/build-2.log` (EXIT=0); none of the others calls `clear()`.
- **No collateral damage.** The successful path is byte-for-byte the same behaviour as before
  (remove both, lift safe-start, re-arm the switch) and is asserted by the pre-existing tests that
  still pass. No project or save format is touched. `clear()` is not used as a limit or a guard by
  any other caller; the new false is returned only when a file really remains, and `safestart.clear`
  already refused that case before this change.
- **Verdict is FIXED, not ALREADY-FIXED.** The prior batch (cluster 4879) fixed only the command's
  report by reading the files back; the engine still flipped `safeStart`, `markerWasPresent` and
  `skipEnabled` regardless, so a failed clear still took the session out of safe-start mode. The new
  test asserts that state and fails on the parent commit's engine code.
- **Sibling commands in `ControlCommandsSafeStartEdit.cpp`** - `safestart.acknowledge`: unaffected,
  it writes the acknowledgement and its handler already asserts the write took effect by reading
  the file back; `safestart.clear`: changed, now driven by the engine's answer, same ids, params,
  schema and `__transaction` block; `safestart.set_skip`: unaffected, a process-scoped switch that
  touches no file, and the failed clear now leaves that switch exactly as the operator set it
  (asserted at `SafeStartTest.cpp:938`).

## Other findings

- `ControlSuccessPathsTest` fails three cases in this container because `QDir().mkpath()` under
  `~/Documents/Zene Studio/presets/...` returns false (controller template save, and the two
  built-in-document cases). The same three failures occur with the product patch reverted
  (`logs/test-6-reverted.log`), so they are environmental and unrelated to this fix.
- `endSession()` also ignores its two `QFile::remove()` results (`src/core/SafeStart.cpp:419-432`).
  Not changed here: its failure leaves a marker that makes the next launch SAFE (a false positive
  safe start), which is the safe direction, and it runs where no caller can act on an answer. If
  the project wants a diagnostic there, it is a separate finding.
- The pre-existing `clearRefusesWhenTheMarkerCannotActuallyBeRemoved` still `QSKIP`s when run as
  root; it did not skip in this run (0 skipped), and the new case needs no such skip because a
  non-empty directory cannot be unlinked by any uid.
