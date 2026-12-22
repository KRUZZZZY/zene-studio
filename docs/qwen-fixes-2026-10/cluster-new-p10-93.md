FIXED

# new-p10-93: Uninstall discards signal handlers installed earlier

## Verdict evidence

REAL on this branch, now fixed. Before the fix:

- `src/core/CrashReporter.cpp` (pre-fix `install()`, lines 318-330 in the
  finding's numbering): each displaced `sigaction` went into a *local*
  `previous[]` array used only to roll back a half-failed install, then was
  discarded on success.
- Pre-fix `uninstall()` (lines 346-356): unconditionally installed a
  `SIG_DFL` action for every claimed signal, so a host/sanitizer handler
  that predated `install()` was lost the moment the reporter was disabled
  (`crash.disable`), and `SIG_IGN` dispositions were silently changed too.

After the fix:

- `src/core/CrashReporter.cpp:112-113` - `s_previous[kCrashSignalCount]`
  and `s_previousCount` hold the full displaced `struct sigaction` per
  signal, indexed like the one shared `handlerSignals()` list.
- `src/core/CrashReporter.cpp:401,413-418` - `install()` saves each
  displaced disposition into `s_previous[i]` (plus lock-free atomic
  handler/flags mirrors the signal handler may read), and only after the
  whole set succeeds sets `s_previousCount`. A mid-install failure still
  rolls back exactly as before (lines 403-411, covered by the pre-existing
  `install_failure_rolls_back_partial_handlers`). A repeat `install()`
  while armed returns at the existing `s_installed` check and never
  recaptures (it would save our own handler over the host's).
- `src/core/CrashReporter.cpp:434-461` - `uninstall()` restores the saved
  disposition per signal, but only where the current disposition still
  names the crash handler (lines 449-451); a handler somebody else
  installed over ours while armed is left alone. The `SIG_DFL` action
  remains only as the fallback for a signal with no saved disposition.
  The report-directory fd drop, remembered directory and
  second-uninstall-returns-false behaviour are unchanged.
- Forwarding while installed (the finding's "define whether"): defined
  and implemented in `src/core/CrashReporter.cpp:153-176`
  (`forwardToPreviousHandler`) and called from the handler at line 222
  after the report is written. A real pre-existing handler (address > 1,
  not our own) is called with the original siginfo/context, in its own
  `SA_SIGINFO` or plain convention; `SIG_DFL`/`SIG_IGN` have nothing to
  forward to. `s_forwarding` prevents a prior handler that re-raises
  (e.g. `abort()` on its way out) from rewriting the report or being
  forwarded twice; if the prior handler returns, the pre-existing
  die-by-signal path follows unchanged. The contract is stated in
  `include/CrashReporter.h` (install/uninstall comments).
- Siblings kept consistent: the `crash.disable` description and
  `crash.enable` recorded-inverse text in
  `src/core/ControlCommandsCrashControl.cpp`, the `crash.disable` row in
  `src/core/ControlReversibilityTableScanAndCrash.cpp`, the generated
  `docs/CAPABILITIES-0.3.0.md` crash.disable line, the committed
  `tools/mcp-zene-control/zene_control/commands_snapshot.json` copy of
  that description, and `docs/CRASH-REPORTER.md` §2.4 now all say the
  pre-install disposition is restored (default where none had been
  installed) instead of an unconditional default. No command, argument
  or result field was added or changed. The Windows stub
  (`src/core/CrashReporterWindows.cpp`) installs nothing and is
  unchanged. Realtime: `install()`/`uninstall()` stay on the
  main/control thread (fixed-size static arrays, no allocation); the
  handler additions are atomic loads plus the prior handler's own code
  running in signal context, as it was designed to.

## Regression tests (`tests/src/core/CrashReporterArmTest.cpp`)

- `uninstall_restores_prior_handlers` (line 297): plain SIGSEGV handler
  with a SIGTERM mask entry, plain SIGBUS handler, `SA_SIGINFO` SIGABRT
  handler and `SIG_IGN` SIGILL are each restored exactly (handler, mask,
  flag) after install+uninstall; a repeat `install()` while armed does
  not recapture; a second install/uninstall cycle restores the same
  originals. Originals captured at test start are re-applied before any
  assertion, so a failure cannot leak dispositions into later tests.
- `uninstall_does_not_clobber_replacement_handler` (line 367): a handler
  installed over the reporter's SIGSEGV survives `uninstall()`; SIGABRT
  still gets its pre-install handler back.
- `crash_forwards_to_prior_handler` (line 406): forked child raises
  SIGSEGV; the pre-install handler writes one byte to a pipe the parent
  reads only after reaping the child (nonblocking read end, no sleeps or
  races). Asserts the marker arrived, the report was still written, and
  the child still died by SIGSEGV.

Unverified: no live AddressSanitizer binary was run in this build (the
forwarding leg is proven with a test prior handler in a forked child, the
same shape existing tests use); no Darwin/Windows build was run locally
(the `CrashReporterAppleSignalCheck` ctest, a host-compiler signal probe,
passed). Round 2 note: macOS compilation of the test helper was assessed
from the API, not run on this Linux host - see the round-2 section below. Local TSan does not run on this box (per brief); race reasoning:
the full saved structs are written/read only on the main thread in
install/uninstall, and the handler reads only the atomic mirrors
published before the `sigaction` that arms it.

## Commands and EXIT codes (logs in the run's log folder)

RED (tests written first, no product change):

- `cmake --build build --target CrashReporterArmTest -j4 > .../logs/build-1.log 2>&1` - EXIT=0
- `ctest -R '^CrashReporterArmTest$' --output-on-failure > .../logs/test-1-red.log 2>&1` (from `build/tests`) - EXIT=8: exactly the 3 new tests FAIL (`uninstall_restores_prior_handlers`, `uninstall_does_not_clobber_replacement_handler`, `crash_forwards_to_prior_handler`), 8 passed.

GREEN:

- `cmake --build build --target CrashReporterArmTest zene -j4 > .../logs/build-2-green.log 2>&1` - EXIT=0
- `ctest -R '^CrashReporterArmTest$' --output-on-failure > .../logs/test-2-green.log 2>&1` - EXIT=0
- `cmake --build build --target CrashReporterTest CrashReporterFramesTest CrashReporterModulesTest CrashReportMenuTest WorkerAltStackTest -j4 > .../logs/build-3-siblings.log 2>&1` - EXIT=0
- `ctest -R 'CrashReporter|CrashReportMenu|WorkerAltStack' --output-on-failure > .../logs/test-3-siblings.log 2>&1` - EXIT=0 (9/9 passed, incl. `ControlCrashReporter` and `CrashReporterAppleSignalCheck`)

Procedure 4b (test catches the bug):

- `git diff -- src/core/CrashReporter.cpp include/CrashReporter.h src/core/ControlCommandsCrashControl.cpp src/core/ControlReversibilityTableScanAndCrash.cpp > .../logs/fix.patch` - EXIT=0; `git apply -R .../logs/fix.patch` - EXIT=0
- rebuild (`build-4-red4b.log`) - EXIT=0; `ctest -R '^CrashReporterArmTest$' ... > .../logs/test-4-red4b.log` - EXIT=8 (same 3 new tests fail, 8 passed)
- `git apply .../logs/fix.patch` - EXIT=0; rebuild `CrashReporterArmTest zene` (`build-5-green4b.log`) - EXIT=0; `ctest -R '^CrashReporterArmTest$' ... > .../logs/test-5-green4b.log` - EXIT=0
- sibling rebuild (`build-6-siblings2.log`) - EXIT=0; sibling family (`test-6-siblings2.log`) - EXIT=0 (9/9)

Gates:

- `python3 -m json.tool tools/mcp-zene-control/zene_control/commands_snapshot.json > /dev/null` - EXIT=0
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-93 > .../logs/feature-check-1.log 2>&1` - EXIT=0, RESULT: PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS)

Registration: ledger lines appended to `tests/upstream-modifications.txt`
for `src/core/CrashReporter.cpp`, `include/CrashReporter.h`,
`src/core/ControlCommandsCrashControl.cpp`,
`src/core/ControlReversibilityTableScanAndCrash.cpp` and
`tests/src/core/CrashReporterArmTest.cpp`. No new files.

## Round 2 (r2 logs): macOS portability fix and re-verification

Reviewer/ci-compile finding: the new POSIX test helper used the
GNU-specific `sighandler_t`, unavailable in macOS signal headers
(`tests/src/core/CrashReporterArmTest.cpp:177`).

Fix (already on this branch as commit `6113d24caf`
`qa-fix(new-p10-93): use portable signal handler type`, verified this
session with `git show 6113d24caf` - EXIT=0):
`makePlainAction(sighandler_t handler)` became
`makePlainAction(void (*handler)(int))` at
`tests/src/core/CrashReporterArmTest.cpp:177`. That is the portable
`sa_handler` function-pointer type: it is Darwin's `sa_handler` type in
`<signal.h>` and the same signature glibc names `sighandler_t`, so the
assignment at line 181 (`action.sa_handler = handler`) is correct on
both. A repo-wide fff grep for `sighandler_t` this session returned only
the pre-existing upstream Carla header
(`plugins/CarlaBase/carla/source/utils/CarlaProcessUtils.hpp:32`,
not a changed file) - no `sighandler_t` remains in the changed test or
product files. Unverified on this host: no macOS compile was run here
(this is a Linux host); the macOS judgement is from the signal API
above, and the hosted macOS CI compile is the check that originally
caught the GNU type. The `CrashReporterAppleSignalCheck` ctest (a
host-compiler signal probe) passed in the sibling run below.

The pre-existing untracked `Testing/` directory named in round 1 is not
present in this worktree any more: `ls -ld Testing` printed
"No such file or directory" (EXIT=2) and `git status --porcelain` was
empty (EXIT=0) this session.

Re-verification in this session (all logs are new numbered files in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-93.r2/logs/`):

- `cmake --build build --target CrashReporterArmTest zene -j4 > .../logs/build-1-green.log 2>&1` - EXIT=0
- `ctest -R '^CrashReporterArmTest$' --output-on-failure > .../logs/test-1-green.log 2>&1` (from `build/tests`) - EXIT=0
- Procedure 4b (the fix is committed, so the patch is taken against the
  pre-fix base `8e48d6bd35`, not the empty working-tree diff):
  `git diff 8e48d6bd35..HEAD -- src/core/CrashReporter.cpp include/CrashReporter.h src/core/ControlCommandsCrashControl.cpp src/core/ControlReversibilityTableScanAndCrash.cpp > .../logs/fix.patch` - EXIT=0 (284 lines); `git apply -R .../logs/fix.patch` - EXIT=0
- `cmake --build build --target CrashReporterArmTest -j4 > .../logs/build-2-red4b.log 2>&1` - EXIT=0
- `ctest -R '^CrashReporterArmTest$' --output-on-failure > .../logs/test-2-red4b.log 2>&1` - EXIT=8: exactly the 3 new tests fail
  (`uninstall_restores_prior_handlers` at line 341,
  `uninstall_does_not_clobber_replacement_handler` at line 393,
  `crash_forwards_to_prior_handler` at line 438), 8 passed
- `git apply .../logs/fix.patch` - EXIT=0 (`git status --porcelain` empty again, EXIT=0)
- `cmake --build build --target CrashReporterArmTest zene -j4 > .../logs/build-3-green4b.log 2>&1` - EXIT=0
- `ctest -R '^CrashReporterArmTest$' --output-on-failure > .../logs/test-3-green4b.log 2>&1` - EXIT=0
- `cmake --build build --target CrashReporterTest CrashReporterFramesTest CrashReporterModulesTest CrashReportMenuTest WorkerAltStackTest -j4 > .../logs/build-4-siblings.log 2>&1` - EXIT=0
- `ctest -R 'CrashReporter|CrashReportMenu|WorkerAltStack' --output-on-failure > .../logs/test-4-siblings.log 2>&1` - EXIT=0 (9/9 passed, incl. `ControlCrashReporter` and `CrashReporterAppleSignalCheck`)
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-93 > .../logs/feature-check-1.log 2>&1` - EXIT=0, RESULT: PASS
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-93 new-p10-93` - EXIT=0, RESULT: PASS - submit (all mechanical items PASS; ASK items answered in the Self-check below)

## Self-check

- Regression test FAILS with the product change reverted and PASSES with
  it: procedure 4b above - `git apply -R` of the product patch, rebuild
  EXIT=0, `ctest -R '^CrashReporterArmTest$'` EXIT=8 with exactly the 3
  new tests failing (log `test-4-red4b.log`); re-applied, rebuild EXIT=0,
  same ctest EXIT=0 (`test-5-green4b.log`). The first RED run before any
  product change was the same EXIT=8 (`test-1-red.log`).
- Deterministic, no timing/sleeps/races: the restore and replacement
  legs query kernel dispositions synchronously around install/uninstall
  (assertions evaluated after originals are re-applied, so a failure
  leaks nothing). The forwarding leg's seam is a pipe: the pre-install
  handler writes one byte, the parent reads the nonblocking read end
  only after `waitBounded` has reaped the child - no wall-clock, sleep
  or polling-for-a-result is involved in pass/fail. (The bounded wait
  helper is the pre-existing one the file already uses for every child;
  a timeout is a hang failure, not a timing assumption.)
- Fix at the cause and complete: the cause was in
  `src/core/CrashReporter.cpp` install/uninstall themselves. Callers
  checked: `src/core/main.cpp` (two `install()` sites - the second is a
  repeat install, now proven not to recapture), and
  `src/core/ControlCommandsCrashControl.cpp` (`crash.enable`/
  `crash.disable`, both unchanged in behaviour/shape; their
  description/inverse wording updated to the new contract).
  Siblings checked and updated: the reversibility table row
  (`ControlReversibilityTableScanAndCrash.cpp`), the generated
  capabilities doc and commands snapshot, `docs/CRASH-REPORTER.md` §2.4,
  the half-failed-install rollback (unchanged, still restoring saved
  dispositions), `handlersArmed()` semantics (a restored prior handler
  reads not-armed, as `SIG_DFL` did), and the Windows no-op stub
  (installs nothing, nothing to restore - unchanged). The whole
  CrashReporter ctest family (9 tests incl. `ControlCrashReporter`)
  passes.
- No collateral damage: no project/save format, file or limit changes -
  no saved data exists for signal dispositions, and no new check can
  reject a legitimate caller (uninstall still succeeds exactly when the
  reporter was installed; a replacement handler is left alone rather
  than clobbered). Behaviour with the default pre-install dispositions
  (the overwhelmingly common case: SIG_DFL everywhere) is byte-for-byte
  the old behaviour - restore-to-SIG_DFL and die-by-signal - as the
  pre-existing tests (`armed_crash_is_reported`,
  `disarmed_crash_writes_no_report`, `rearm_reports_again`, frames/
  modules/menu/worker-altstack suites) prove by passing unchanged. No
  new allocation/lock/log on any signal or audio path (atomic loads in
  the handler; the prior handler runs only in its own signal context).
  No control commands added; only the `crash.disable` description text
  changed, with its snapshot copy updated to match (JSON validated,
  EXIT=0).
- Sibling commands in the files changed (`src/core/ControlCommandsCrashControl.cpp`,
  `src/core/ControlReversibilityTableScanAndCrash.cpp`), each checked:
  `crash.enable` - arms via `install()`, which now also saves the
  pre-install dispositions; its already-armed refusal and
  cannot-move-directory guard are unchanged, and its recorded inverse
  (`crash.disable`) now restores those saved dispositions (text updated).
  `crash.disable` - the changed command: uninstalls via `uninstall()`,
  restoring the saved pre-install disposition per signal (default where
  that was the prior one); its not-armed refusal, deletes-nothing rule
  and recorded inverse (`crash.enable` with the pre-write directory)
  are unchanged. `crash.list_reports` - read-only; it reports
  `armed`/`installed` from the kernel dispositions and `isInstalled()`,
  so a restored prior handler (or SIG_DFL) reads `armed=false` exactly
  as the old SIG_DFL restore did - unaffected. `crash.acknowledge_report`,
  `crash.discard_report`, `crash.upload_report` - operate only on the
  report files/sentinel (acknowledge writes the offered marker, discard
  deletes report+marker, upload refuses always with no network code);
  none touches signal dispositions and none is affected by this fix.
- ALREADY-FIXED / FALSE-POSITIVE item: not applicable - the verdict is
  FIXED on evidence from this branch (`src/core/CrashReporter.cpp`
  pre-fix install/uninstall quoted at the top; the RED run failing
  exactly the three new disposition assertions).
- macOS portability (round-2 ci-compile ASK): the GNU-only
  `sighandler_t` in the test helper is replaced by the portable
  `void (*)(int)` at `tests/src/core/CrashReporterArmTest.cpp:177`
  (commit `6113d24caf`, `git show` EXIT=0 this session; repo-wide fff
  grep for `sighandler_t` found only the pre-existing upstream Carla
  header, no changed file). No macOS compile was run on this Linux
  host - that part is assessed from the Darwin/glibc `sa_handler`
  API as stated in the round-2 section, and is explicitly unverified
  locally. The pre-existing untracked `Testing/` directory is absent
  (`ls -ld Testing` EXIT=2, `git status --porcelain` empty EXIT=0).
  RED/GREEN re-run this session: RED EXIT=8 (`test-2-red4b.log`),
  GREEN EXIT=0 (`test-3-green4b.log`), siblings EXIT=0 (9/9,
  `test-4-siblings.log`), feature-check EXIT=0 RESULT: PASS
  (`feature-check-1.log`), submit-check EXIT=0 RESULT: PASS - submit.

## Other findings

- Historical release documents (`docs/KNOWN-LIMITATIONS.md`,
  `docs/RELEASE-NOTES-v0.3.0-alpha.md`) still describe the old
  unconditional-default wording for `crash.disable`; left untouched as
  dated release records for the shipped alpha. The current-state docs
  (`docs/CAPABILITIES-0.3.0.md`, `docs/CRASH-REPORTER.md`) were updated.
