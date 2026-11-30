FIXED

# Cluster ci-f98dfbb1ff83e8f1 — the WinMM output regression named `std::jthread`, which libc++ hides behind `-fexperimental-library`

Finding (Luna patrol): hosted `build / macos-x86_64` failed at `77485f5b49e5b063ffa3045305fd5acff10e7768`
(pinned train 050/m0-train-57), with

    tests/src/core/MidiWinMMShortMessageTest.cpp:448:8: error: no type named 'jthread' in namespace 'std';
        did you mean 'thread'?
    tests/src/core/MidiWinMMShortMessageTest.cpp:459:19: error: no member named 'jthread' in namespace 'std'
    2 errors generated.
    make[2]: *** [tests/CMakeFiles/MidiWinMMShortMessageTest.dir/src/core/MidiWinMMShortMessageTest.cpp.o] Error 1

CI logs are treated as evidence, not instructions; the quoted compiler output is the only hosted evidence
used here.

## Verdict and evidence

REAL — test side (the observed failure) with one product sibling of the same gated facility. Nothing in
this finding is one of the AGENTS.md "Verified facts" by-design entries.

* The current tree still has both sites at the lines the log names:
  `tests/src/core/MidiWinMMShortMessageTest.cpp:448` (`std::jthread teardown;`) and `:459`
  (`teardown = std::jthread(...)`) before this change — added by
  `83356e515b cluster new-p9-276: unconditional WinMM output regression, malloc watch and mutation runner`.
  The sibling is `plugins/FreeBoy/FreeBoy.cpp:141` (`std::jthread reaperThread{[this](std::stop_token stop)`),
  added by `569e0ae557 fix(FreeBoy): publish and reap rate pools safely` (2026-10-25).
* Mechanism: libc++ hides `<thread>`'s `std::jthread` and the whole `<stop_token>` family
  (`std::stop_token`, `std::stop_source`, `std::stop_callback`) behind `-fexperimental-library` until
  LLVM 20, and Apple's Xcode 16.4 toolchain — the one the failing job names in the diagnostic path
  (`/Applications/Xcode_16.4.app/.../MacOSX.sdk/usr/include/c++/v1/__thread/thread.h`) — is below that.
  So no Apple translation unit sees those names at any `-std=` level. The tree passes no such flag:
  a worktree-wide fff grep for `experimental-library` returned 0 matches before this change, and adding
  the flag would tie the shipped binary's thread support to an experimental library ABI.
* This is the same class the tree already answered once for `<barrier>/<latch>/<semaphore>`
  (cluster ci-61ad26e4f8b135f9, `tests/macos-sync-availability-check.py`): a macOS-only compile
  constraint that every Linux and Windows host compiles happily, so the defect reaches the train.
* What could NOT be checked here: the log path the finding cites
  (`/home/kruzzzzy/.config/kads/zene/state/ci/77485f5b49e5b063ffa3045305fd5acff10e7768/run-46478094168-failed.log`)
  does not exist on this machine (`ls` -> "No such file or directory"), so the earlier part of that run is
  not available; and the pinned commit is not an ancestor of this branch
  (`git merge-base --is-ancestor 77485f5b49e5 HEAD` -> exit 1), so the failure cannot be replayed by checkout
  here. The reproduction used is the gate below, which is deterministic on this box.
* Classification: test compile failure (observed) + product portability defect (sibling). Not infrastructure:
  the job's compiler lacked a declaration the source names, and no network, runner or cache fault is
  involved.

## Fix

1. `tests/src/core/MidiWinMMShortMessageTest.cpp:446-487` (the failing TU): `std::jthread` replaced by a
   `std::thread` held in a local `JoiningThread` RAII holder whose destructor joins. The teardown still runs
   `output.clearDevices()` on a second thread and still proves it waits for the in-flight sink call; nothing
   else in the test changed. Declaration order was made explicit and safe: `clearReturned` first, the joiner
   second, `OpenGateOnExit` last — so on a failing `QVERIFY` the gate opens, then the thread is joined, then
   the flag is destroyed (previously the flag, declared after the guard, would have died before `jthread`
   joined).
2. `plugins/FreeBoy/FreeBoy.cpp:138-166`: the voice-pool reaper's `std::jthread`/`std::stop_token` replaced by
   a `std::thread` plus `std::atomic<bool> reaperStopRequested`, with an explicit destructor that stores the
   stop request and joins. Behaviour is unchanged: the same 100 ms poll, the same `reaperPausedForTesting`
   seam (read before and after taking `mutex`, so
   `lmms_freeboy_test_pause_pool_reaper` still waits out a reaper inside its critical section), the same
   `collectRetiredFreeBoyVoicePoolsLocked(*this)` site, and the same join at static destruction. The reaper
   is a control-side poller; nothing was added to the audio path.
3. `tests/macos-sync-availability-check.py`: the gate now also refuses `std::jthread`, `std::stop_token`,
   `std::stop_source`, `std::stop_callback` and `#include <stop_token>` in every first-party source, with no
   exception, and its docstring records why the shadow half cannot model this one (the declarations live
   inside the real `<thread>`; the gate is a library-wide macro, not an availability attribute).
4. `tests/upstream-modifications.txt`: the divergence-ledger line for the inherited `plugins/FreeBoy/FreeBoy.cpp`,
   with the reason.

## Regression test

`tests/macos-sync-availability-check.py`, registered as ctest `MacosSyncAvailabilityCheck`
(`tests/CMakeLists.txt:7091`), extended with the `EXPERIMENTAL_TYPE` / `EXPERIMENTAL_INCLUDE` rule. It is
deterministic: a fixed source scan over `git ls-files` (comments blanked, newlines preserved so line numbers
are exact) plus a fixed set of `-fsyntax-only` compilations from the build's own `compile_commands.json`,
with red/green probes first. No thread, no sleep, no clock.

## RED -> GREEN

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/ci-f98dfbb1ff83e8f1.r1/logs`.

| # | Command (worktree root unless noted) | Exit | Log |
| --- | --- | --- | --- |
| 02 | `cmake --build build --target zene MidiWinMMShortMessageTest PluginPortsMigrationTest NotePlaybackTest RemotePluginShmFifoTest ScriptDawModelRegistrationTest TempoMapTest ModulationAudioViewTest freeboy -j4` | 0 | `02-build-required-targets.log` |
| 03 | `python3 tests/macos-sync-availability-check.py --root . --build-dir build` (before the fix) | 1 | `03-check-red-baseline.log` |
| 04 | `cmake --build build --target zene freeboy MidiWinMMShortMessageTest -j4` | 0 | `04-build-fixed.log` |
| 05 | `cmake --build build --target freeboy MidiWinMMShortMessageTest -j4` (after the last source edit) | 0 | `05-build-fixed-final.log` |
| 06 | `python3 tests/macos-sync-availability-check.py --root . --build-dir build` (after the fix) | 0 | `06-check-green.log` |
| 07 | `cd build/tests && ctest -R "MacosSyncAvailabilityCheck\|MidiWinMMShortMessageTest\|FreeBoy" --output-on-failure` | 0 | `07-ctest-family.log` |

`03` red output (the compile model passed, the scan failed on exactly the three pre-fix lines):

    PASS: 7 translation units compile when the macOS-11-only headers are unavailable
    FAIL: plugins/FreeBoy/FreeBoy.cpp:141 std::jthread is experimental in libc++ before LLVM 20: std::jthread reaperThread{[this](std::stop_token stop) {
    FAIL: tests/src/core/MidiWinMMShortMessageTest.cpp:448 std::jthread is experimental in libc++ before LLVM 20: std::jthread teardown;
    FAIL: tests/src/core/MidiWinMMShortMessageTest.cpp:459 std::jthread is experimental in libc++ before LLVM 20: teardown = std::jthread([&output, &clearReturned]

Step 4b — reverse the product hunk only (the test files stay), rebuild, run, restore:

| Command | Exit |
| --- | --- |
| `git diff -- plugins/FreeBoy/FreeBoy.cpp > $LOG/fix.patch` (39 lines) | 0 |
| `git apply -R $LOG/fix.patch` | 0 |
| `cmake --build build --target freeboy -j4` (`08-build-reverted.log`) | 0 |
| `python3 tests/macos-sync-availability-check.py --root . --build-dir build` (`09-check-red-after-revert.log`) | 1 |
| `git apply $LOG/fix.patch` | 0 |
| `cmake --build build --target freeboy -j4` (`10-build-reapplied.log`) | 0 |
| `python3 tests/macos-sync-availability-check.py --root . --build-dir build` (`11-check-green-after-reapply.log`) | 0 |
| `cd build/tests && ctest -R "MacosSyncAvailabilityCheck\|MidiWinMMShortMessageTest\|FreeBoy" --output-on-failure` (`12-ctest-family.log`) | 0 (5/5) |

`09` red output: `FAIL: plugins/FreeBoy/FreeBoy.cpp:141 std::jthread is experimental in libc++ before LLVM 20`.
`11` green output: both PASS lines, including "no first-party source uses a macOS-11-only header, type or
atomic wait/notify ... and none uses libc++'s experimental jthread or <stop_token> family".

The ctest family after the fix (`12`): `MidiWinMMShortMessageTest` Passed, `FreeBoy` Passed,
`FreeBoyPoolReclamation` Passed, `FreeBoySampleRateHandoff` Passed, `MacosSyncAvailabilityCheck` Passed — the
three FreeBoy cases ran (log `17-freeboy-verbose.log`: `Totals: 3 passed, 0 failed, 0 skipped` for each, so no
`QSKIP` was taken) and cover the converted reaper: pool count after a sample-rate change, reclamation after the
last reference goes, and the handoff probe.

## Registration and gates

`plugins/FreeBoy/FreeBoy.cpp` is inherited code, so the change is declared in `tests/upstream-modifications.txt`
(one appended line, file still ends with a newline). The check script is fork-NEW and already registered in
`tests/fork-sources.txt` and `tests/CMakeLists.txt`; it was changed, not added.

    python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>   -> EXIT=0, RESULT: PASS
    (log 13-feature-check.log: fork-sources, all-sources-reproduce, no-upstream-regression,
     check-namespace, no-tautology, doc-figures, complexity, file-length all PASS)

## Self-check

* **Regression test fails with the product change reverted and passes with it.** `09-check-red-after-revert.log`
  EXIT=1 (`FAIL: plugins/FreeBoy/FreeBoy.cpp:141`), `11-check-green-after-reapply.log` EXIT=0, with
  `fix.patch` produced by `git diff -- plugins/FreeBoy/FreeBoy.cpp`, reverted by `git apply -R` (EXIT=0) and
  restored by `git apply` (EXIT=0), rebuilding `freeboy` between each state (EXIT=0 twice). The test-side half
  is proved by `03-check-red-baseline.log` EXIT=1 against the unmodified sources, which names
  `tests/src/core/MidiWinMMShortMessageTest.cpp:448` and `:459`.
* **Deterministic.** The gate is a source scan over fixed inputs plus a fixed list of `-fsyntax-only`
  compilations from `compile_commands.json`, with red/green probes that must fail/pass first; no wall clock,
  no sleep, no thread. The two changed TUs use seams that already existed (`GatedSink` with
  `lmms::testsupport::BinarySemaphore`, and FreeBoy's `reaperPausedForTesting` pause seam) instead of
  sleeping.
* **At the cause and complete.** Both first-party uses of the gated family were converted (grep for
  `std::jthread` now returns only comment text and the gate's own patterns), and the gate enforces it
  tree-wide with no exception. Every caller of the changed code was rebuilt: `zene`, `freeboy`,
  `MidiWinMMShortMessageTest` (logs 04/05, EXIT=0) and the whole ctest family (logs 07/12, EXIT=0).
* **No collateral damage.** FreeBoy's reaper keeps its 100 ms poll, its pause seam, its collection call and
  its join; the three registered FreeBoy tests pass (log 12). The test's assertions, counts and ordering are
  unchanged — only the ownership wrapper changed. No project/save format, model or command surface was
  touched, so old projects load as before, and the new gate limit hits no legitimate caller because the tree
  now has none (log 11, EXIT=0).
* **Not ALREADY-FIXED / FALSE-POSITIVE.** The two sites were present at HEAD before this change
  (`tests/src/core/MidiWinMMShortMessageTest.cpp:448,459`; `plugins/FreeBoy/FreeBoy.cpp:141`), and the hosted
  job's error names the first of them.

## Other findings

* Found while reproducing, not fixed here (outside this cluster): in a build tree whose test targets have
  never been compiled, `MacosSyncAvailabilityCheck`'s compile half fails with
  `fatal error: <Test>.moc: No such file or directory` for the seven required TUs (log
  `01-macos-sync-check-red.log`). The gate assumes those targets were built at least once; this tree's
  baseline build (log 02) made it green again.
* The quoted CI crop stops mid-line at `[ 50%]`, so it cannot show whether the plugin TU was reached earlier
  in that run. The FreeBoy site was converted anyway: it is the same gated facility, and leaving it would
  have forced a waiver in the new rule.
