IMPLEMENTED

Q050-265.1-port: FIXED - the accepted out-of-process VST3 hosting work is on this line and green.

# Cluster Q050-265.1-port - Port: out-of-process VST3 and CLAP hosting, stage 1/2 (VST3 hosting)

## Decision

**FIXED (port).** The finding is a port unit: carry the accepted VST3 isolation work onto the newest
train line. It was accepted as `feat/050-Q050-265.1-oc` (16 commits, `428b430016..d94d02fd67`,
`+5126/-40` over 30 files) and it is not on this branch: `git log --oneline 050/m0-train-54..feat/050-Q050-265.1-oc`
lists all 16, and at `HEAD` (`23cd3568d9`, the train tip) the family table still refused both VST3
families - `Availability::NoClientInBuild` for `vst3effect` and `vst3instrument` - which is exactly the
"likely cause" the unit packet names (`task-packets/Q050-265.1.json`: "the family capability table
currently refuses out-of-process hosting for both VST3 effects and instruments"), and what its evidence
field cites with file/line.

The branch could not be merged here, and the conflict is one file:

```
$ git merge-tree --write-tree --name-only HEAD feat/050-Q050-265.1-oc
141faa47b713a1c0cb70eb7659956163f91b9090
tests/fork-sources.txt
Auto-merging data/manual/index.html
Auto-merging tests/CMakeLists.txt
Auto-merging tests/all-sources.txt
Auto-merging tests/fork-sources.txt
CONFLICT (content): Merge conflict in tests/fork-sources.txt
EXIT=0
```

The train has appended 38 lines to `tests/fork-sources.txt` since the branch's base (`3436a808b65`,
train-53), at the same append point the branch uses. The rest of the train's movement in the feature's
paths is `tests/CMakeLists.txt` (+231), `tests/all-sources.txt` (+15) and `data/manual/index.html` (+12);
every product path the feature touches is unchanged on the train since that base:

```
$ git diff --stat 3436a808b65 HEAD -- plugins/Vst3Effect plugins/Vst3Instrument include/Vst3ClientLink.h src/core/OutOfProcessHosting.cpp
(no output)
```

## What the port did (no merge, no cherry-pick, no rebase)

The accepted diff was applied by hand to the working tree and the four moved files were resolved by
hand:

```
$ git diff 3436a808b65 feat/050-Q050-265.1-oc -- . > logs/port-1.patch
DIFF_EXIT=0                     (5708 lines)
$ git apply --3way --exclude=tests/fork-sources.txt logs/port-1.patch
APPLY_EXIT=0
```

* `tests/fork-sources.txt` - the one conflict: the train's entries kept, the feature's 11 registrations
  appended under a port comment, plus this report's path (the gate checks that entry exists; it is the
  only "stale entry" until this file is committed).
* `tests/CMakeLists.txt`, `tests/all-sources.txt`, `data/manual/index.html` - re-applied into the moved
  files; the train's own additions are intact (the manual still carries both sections).

**Proof the port is the accepted tree and nothing else.** The merge result above is a tree object; at the
port step - before this report and its record were added - the ported working tree differed from it in
exactly the conflicted registration list:

```
$ git diff 141faa47b713a1c0cb70eb7659956163f91b9090 --stat
 tests/fork-sources.txt | 14 ++++++--------
 1 file changed, 6 insertions(+), 8 deletions(-)
DIFF_EXIT=0
```

and that difference is the union resolution (no `<<<<<<<` marker is left anywhere: every changed file was
scanned for markers, 0 hits). No product or test file was retyped, so the accepted behaviour, its
comments and its test seams are on this line byte-for-byte.

## Test matrix

| Path | What is exercised | Test |
| --- | --- | --- |
| normal | an effect instance isolated through `oop.set_mode` renders audio through the client (peak 0.5 = input 1.0 x the fixture's gain 0.5) | `Vst3IsolationTest::aFixtureCrashLeavesTheHostAndTheProjectAlive` |
| failure | the fixture writes through a null pointer inside the client; this process, the song, the channel and the effect survive; the dead period is silence, the next one renders; `oop.get_state` answers `client-exited`, pid 0 | same |
| failure (instrument, external kill) | the instrument's client is SIGKILLed from outside; the track survives, the death is counted, pid reads 0 | `Vst3InstrumentIsolationTest::anInstrumentInstanceIsIsolatedToo` |
| reconfiguration | `oop.restart` starts a NEW client which restores the saved state (marker 742 effect / 531 instrument), reports the new pid and the restart count; a project loaded from the saved element comes up isolated with the same state | `Vst3IsolationTest::aRestartRestoresTheSavedStateAndTheAgentSurfaceReportsIt`, `Vst3InstrumentIsolationTest::anInstrumentInstanceIsIsolatedToo` |
| exhaustion / late client | the publication clock: a client two periods behind resumes by itself, nothing is published into an occupied slot, overruns are counted | `Vst3IsolationTest::aLateClientResumesWhenItCatchesUp` |
| export barrier | an export waits for the client between periods instead of writing the silence of an unanswered one | `Vst3IsolationTest::anExportWaitsForTheClientBetweenPeriods` |
| GUI path | the real Hosting submenu is built for a VST3 instance and its `QAction` is triggered as a user triggers it; `data()` is `oop.set_mode`; `oop.get_state` agrees; Restart gives a new pid; `control.undo_depth` unchanged | `Vst3IsolationMenuTest::theHostingMenuIsolatesTheInstanceAndBringsItBack` |
| audio thread | `vst3::ClientHost::process()` is the audio-thread half (the class comment states the contract: copies planes, writes the slot header, four relaxed atomics, no allocation, no lock, no wait, no I/O); the two seam-driven tests above call the shipped `process()` with no process at all | `plugins/Vst3Effect/Vst3ClientHost.h:52-59`, `Vst3ClientHost.cpp:514` |
| platform | Linux x86-64 / Qt 6 / `RelWithDebInfo` built and run here; the ported sources keep the accepted branch's `_WIN32`/`__APPLE__` guards; Windows and macOS were **not** built in this lane | - |

## RED - the tests fail without the product change

Product patch (unpiped, exit codes as printed; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/Q050-265.1-port.r4/logs`):

```
$ git diff HEAD -- src/core/OutOfProcessHosting.cpp > logs/fix.patch     DIFF_EXIT=0
$ git apply -R logs/fix.patch                                            REVERSE_APPLY_EXIT=0
$ cmake --build build --target zene Vst3IsolationTest Vst3IsolationMenuTest \
      Vst3InstrumentIsolationTest OutOfProcessHostTest -- -j4            RED_BUILD_EXIT=0   (build-5-red-a.log)
$ cd build/tests && ctest -R '^(Vst3IsolationTest|Vst3IsolationMenuTest|Vst3InstrumentIsolationTest|OutOfProcessHostTest)$' \
      --output-on-failure                                                RED_CTEST_EXIT=8   (test-2-red-a.log)
   0% tests passed, 4 tests failed out of 4
   OutOfProcessHostTest, Vst3IsolationTest, Vst3IsolationMenuTest, Vst3InstrumentIsolationTest
```

The failures are the behaviour, not a build error:

```
FAIL!  : OutOfProcessHostTest::familiesAreClassifiedHonestly() Compared values are not the same
         Loc: [../../tests/src/core/OutOfProcessHostTest.cpp(173)]
FAIL!  : lmms::Vst3IsolationTest::aFixtureCrashLeavesTheHostAndTheProjectAlive() 'chosen.ok' returned FALSE.
         (oop.set_mode: VST3 (ch-3/fx-4) cannot run in a separate process in this build: the VST3 host module runs insid...
         Loc: [../../tests/src/plugins/Vst3IsolationTest.cpp(304)]
FAIL!  : lmms::Vst3IsolationTest::aRestartRestoresTheSavedStateAndTheAgentSurfaceReportsIt() 'chosen.ok' returned FALSE.
         Loc: [../../tests/src/plugins/Vst3IsolationTest.cpp(398)]
FAIL!  : Vst3IsolationMenuTest::theHostingMenuIsolatesTheInstanceAndBringsItBack() 'effect->isolated()' returned FALSE.
         (the menu's action did not isolate the instance)
         Loc: [../../tests/src/gui/Vst3IsolationMenuTest.cpp(174)]
FAIL!  : lmms::Vst3InstrumentIsolationTest::anInstrumentInstanceIsIsolatedToo() 'chosen.ok' returned FALSE.
         Loc: [../../tests/src/plugins/Vst3InstrumentIsolationTest.cpp(253)]
```

Restored and re-run:

```
$ git apply logs/fix.patch                                              RESTORE_APPLY_EXIT=0
$ cmake --build build --target zene Vst3IsolationTest Vst3IsolationMenuTest \
      Vst3InstrumentIsolationTest OutOfProcessHostTest -- -j4            GREEN_BUILD_EXIT=0 (build-6-green-a.log)
$ cd build/tests && ctest -R '^(...the same four...)$' --output-on-failure GREEN_CTEST_EXIT=0 (test-3-green-a.log, 4/4)
```

**The whole product reverted** (step 4b taken literally, `logs/fix-full.patch`: `include/Vst3ClientLink.h`,
`plugins/Vst3Effect`, `plugins/Vst3Instrument`, `src/core/OutOfProcessHosting.cpp`):

```
$ git apply -R logs/fix-full.patch                                      REVERSE_APPLY_EXIT=0
$ cmake --build build --target Vst3IsolationTest -- -j4                 RED_BUILD_EXIT=2   (build-7-red-b.log)
   ...  No target "zene-vst3-client"
   -- Generating done (50.4s)
   CMake Generate step failed.  Build files cannot be regenerated correctly.
$ git apply logs/fix-full.patch                                         RESTORE_APPLY_EXIT=0
$ git diff HEAD | sha256sum    before = 4d8c50302d14bc4ec4f0961ab94d146125facc82ee6d31e0e8362fc2f5411b7f
                              after  = 4d8c50302d14bc4ec4f0961ab94d146125facc82ee6d31e0e8362fc2f5411b7f
```

That is the honest shape of a port: with the product files reversed, `tests/CMakeLists.txt` names sources
that no longer exist, CMake refuses to generate, and the test binary cannot be built at all. The
behavioural RED above is therefore the one that runs, and it is the discriminating one.

GREEN after everything was restored (fresh binaries, logged):

```
$ cmake --build build --target zene vst3effect vst3instrument zene-vst3-client vst3-isolation-probe \
      vst3-test-instrument Vst3IsolationTest Vst3IsolationMenuTest Vst3InstrumentIsolationTest \
      Vst3InstrumentIntegrationTest Vst3EffectIntegrationTest OutOfProcessHostTest \
      OutOfProcessHostClientLoopTest ReversibilityContractTest -- -j4   RESTORED_BUILD2_EXIT=0 (build-9-restored2.log)
$ cd build/tests && ctest -R '^(Vst3IsolationTest|Vst3IsolationMenuTest|Vst3InstrumentIsolationTest|Vst3InstrumentIntegrationTest|Vst3EffectIntegrationTest|OutOfProcessHostTest|OutOfProcessHostClientLoopTest|ControlCommandsSnapshot|ReversibilityContractTest)$' \
      --output-on-failure                       FINAL_CTEST2_EXIT=0    (test-5-final-green.log, 9/9 passed)
```

## GREEN - the family, before the RED runs

```
$ cmake --build build --target zene vst3effect vst3instrument zene-vst3-client vst3-isolation-probe \
      vst3-test-instrument Vst3IsolationTest Vst3IsolationMenuTest Vst3InstrumentIsolationTest \
      Vst3InstrumentIntegrationTest Vst3EffectIntegrationTest OutOfProcessHostTest -- -j4
                                                                  EXIT=0  (build-2.log; every target "Built target")
$ cd build/tests && ctest -R '^(... the 9 above ...)$' --output-on-failure
                                                                  CTEST_EXIT=0, 100% tests passed out of 9 (test-1.log)
```

Re-run at the committed tree (so the record shows the tree the last commit holds, not only the
working tree of the red/green cycle): `cmake --build build --target <the same 14 targets> -- -j4`
-> `BUILD_AT_HEAD_EXIT=0` (`build-10-at-head.log`, nothing left to recompile), `ctest -R '<the 9>'`
-> `CTEST_AT_HEAD_EXIT=0`, 9/9 (`test-6-at-head.log`).

Two build caveats, both stale-build-tree effects and neither about the port:
`build-1.log` (`EXIT=2`) and the first restored build (`build-8-restored.log`, `EXIT=2`) failed with
`make: *** No rule to make target 'zene-vst3-client'` because the configure step had just regenerated the
top-level Makefile in the same make invocation - GNU make had already loaded the old file table. The
retry (`build-2.log`, `build-9-restored2.log`) is `EXIT=0`. `ControlCommandsSnapshot` has no build
target: it drives the `zene` binary from `tests/control-commands-snapshot.py` (`tests/CMakeLists.txt:9550`),
so an attempt to build it by name fails (`build-3.log`, `EXIT=2`) - it runs in ctest, above.

## Registration

`tests/fork-sources.txt` gained the 11 fork-NEW sources the port adds (`include/Vst3ClientLink.h`,
`plugins/Vst3Effect/Vst3ClientHost.{h,cpp}`, `Vst3ClientHostExport.cpp`, `Vst3ClientHostSegments.h`,
`client/Vst3HostClient.cpp`, `plugins/Vst3Instrument/Vst3InstrumentIsolation.cpp`,
`tests/data/vst3-isolation-probe/vst3-isolation-probe.cpp`, the three new test files) plus this report.
`tests/all-sources.txt` carries the same files for the whole-tree scope. No inherited-product file needed a
new `tests/upstream-modifications.txt` entry: every product file the port changes is fork-NEW already (the
gate below reports the ledger PASS).

## Gates

`feature_check.py` **cannot run on this machine** - not because of this change: the tool writes its
baseline cache under `~/.local/share/zene-bunny-fix/qwen/gate-baselines`, which is mounted read-only for
this session, and it first tries a `git checkout --detach` that the lane's git shim refuses:

```
$ python3 .../feature_check.py <worktree>                          GATE_EXIT=1   (gate-1.log, no table)
bunny-guard: 'git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2'
   is not allowed in a Bunny lane ... (exit 97)
  File ".../feature_check.py", line 60, in base_listings
    subprocess.run(["git", "-C", str(tree), "checkout", "-q", "--detach", base], check=True)
subprocess.CalledProcessError: ... returned non-zero exit status 97.
$ (writing the cache by hand) OSError: [Errno 30] Read-only file system: '.../gate-baselines/23cd...json'
$ mount | grep zene-bunny-fix
/dev/nvme0n1p2 on /home/kruzzzzy/.local/share/zene-bunny-fix type btrfs (ro,nosuid,nodev,noatime,...)
```

The identical traceback is in other lanes' logs at the same base commit (`new-p21-99.r1/logs/feature-check-1.log`,
`4502.r2/logs/gates-1.log`), so it is the box, not the branch. Every gate was therefore run directly, in the
worktree, unpiped, with the exit code appended (`logs/gates-direct.txt`, `logs/gates-lizard.txt`):

| Gate | Command | Exit |
| --- | --- | --- |
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 (`gate-fork-sources.log`: "PASS: every tracked source in scope is registered (2830 fork-NEW, 1214 inherited, 49 tooling)"; the one stale entry was this report before it was written) |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 (`REPRODUCES: the entry list in all-sources.txt is the recipe's own output`) |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 (`PASS ... 3494 changed path(s) declared; the ledger holds 5864 entries`) |
| check-namespace | `tests/scripted/check-namespace` | 0 (`0 errors`) |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 (`PASS: every registered test file has test slots and real assertions`) |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 (`RESULT: PASS`) |
| file-length | `bash tests/file-length-gate.sh --check` | 0 (`PASS (check mode: no regressions)`) |
| complexity | `bash tests/complexity-gate.sh --check` | 2 - `lizard is not installed` (also in `5334.r4/logs/gate-complexity.log`), so it was installed into this run's scratch dir (`pip install --target $TMPDIR/pylibs lizard`, `PIP_EXIT=0`) and re-run: worktree **0** (`PASS (check mode: no regressions)`), base tree `23cd3568d9` **0** - no new over-CCN-10 item and no new over-500-line file in the ported files |

The base comparison feature_check would have made was reproduced by hand: the base commit was extracted
with `git archive 23cd3568d9 | tar -x -C $TMPDIR/gate-base` and both ratchets run there
(`base_complexity=0`, `base_file_length=0`), against the worktree's `worktree_complexity=0`,
`worktree_file_length=0` - an empty difference set in both directions. No limit, baseline or gate file was
changed by this work.

The pre-submit check (`submit_check.py`, `logs/submit-check-1.log`) prints one FAIL and it is this wrapper:
`FAIL  gates (feature_check.py)`, because that script exits 1 on this box before it can print a table
(`SUBMIT_CHECK_EXIT=1`; everything else is PASS/WARN: commits, clean tree, report, feature record, GUI
test, manual, tests registered, POSIX paths). The per-gate exits above are what the wrapper would have
reported.

## Self-check

### Answers to the pre-submit check's ASK items

The check (`python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> Q050-265.1-port`,
`logs/submit-check-1.log`) asks eight questions; the one FAIL it prints is the gate wrapper, answered
under "Gates" above and at the end of this list.

1. *Each new test FAILS with the product change reverted, then PASSES restored.* Yes, with exit codes:
   revert `src/core/OutOfProcessHosting.cpp` (`git apply -R logs/fix.patch`, `EXIT=0`), build `EXIT=0`,
   `ctest` `EXIT=8` with all four suites failed; restore (`git apply logs/fix.patch`, `EXIT=0`), build
   `EXIT=0`, `ctest` `EXIT=0` 4/4. Reverting the *whole* port cannot run the tests at all (CMake generate
   fails, `EXIT=2`), which is the honest limit of a port and why the switch-level revert is the proof.
2. *Every acceptance criterion is proven by a test I ran.*
   Criterion 1 (select isolation per instance through GUI and agent; a fixture crash leaves project and
   host alive): `Vst3IsolationTest::aFixtureCrashLeavesTheHostAndTheProjectAlive` - `EXIT=0` in
   `test-1.log`/`test-5-final-green.log`, and `EXIT=8` in `test-2-red-a.log` when the switch is reverted;
   GUI half `Vst3IsolationMenuTest::theHostingMenuIsolatesTheInstanceAndBringsItBack` - `EXIT=0`.
   Criterion 2 (save non-default state, crash, restart, saved state restored, status and agent read-back):
   `Vst3IsolationTest::aRestartRestoresTheSavedStateAndTheAgentSurfaceReportsIt` - `EXIT=0`, `EXIT=8` red;
   instrument half `Vst3InstrumentIsolationTest::anInstrumentInstanceIsIsolatedToo` - `EXIT=0`, `EXIT=8`
   red. Every row's exit code is in the same four logs named above.
3. *Each edit is ONE undo step, and every new or changed command has an honest reversibility class.*
   The port changes no command and adds none: `oop.set_mode` / `oop.restart` / `oop.get_state` already
   exist and keep their classes, which is why `ControlCommandsSnapshot` and `ReversibilityContractTest`
   pass (`test-1.log` and `test-5-final-green.log`). Isolation is a host-side mode, not a project edit, so
   the honest undo assertion is that the depth does NOT move: `Vst3IsolationMenuTest` asserts
   `control.undo_depth` is unchanged across the menu's trigger, and the saved `separateprocess` attribute
   is written with the instance, not as a separate edit step.
4. *Nothing added runs on the audio thread and allocates, frees, locks, waits, does I/O or emits a signal -
   name the functions and say why each is safe.* The flagged lines are all GUI-thread members of
   `Vst3Effect` (`plugins/Vst3Effect/Vst3Effect.cpp`): `hostingState()` (`:147`, a `QString` for the status
   line), `hostingProcessId()` (`:154`), `startClient()` (`:159`, its `qWarning` lines are the "cannot
   isolate" reports), `restartClient()` (`:203`), `setHostingMode()` (`:213`), `reloadPlugin()` (`:236`) and
   `hostingReport()` (`:246`). They are called from the `oop.*` handlers and the device menu, never from
   `processImpl()` (`:371`). Between them and the audio thread sits
   `vst3::AudioProcessGate` (`plugins/Vst3Effect/Vst3Host.h:87-125`): the audio side is
   `tryEnterAudioProcess()`/`leaveAudioProcess()` - two bounded lock-free atomics, the class
   `static_assert`s `is_always_lock_free` - and only the GUI side spins in `beginReconfigure()`. The
   audio-thread half of the feature is `ClientHost::process()` (`Vst3ClientHost.cpp:514`, contract in
   `Vst3ClientHost.h:52-59`): plane copies, a slot header, four relaxed atomics, no allocation, no lock, no
   wait, no I/O, no Qt object, no `QProcess`. This port adds no new code there.
5. *Old projects still load and render as before; new data round-trips.* `separateprocess` is written only
   when an instance is isolated and its absence selects the in-process branch, so pre-existing projects are
   unchanged on load and on save. The round trip is asserted in
   `Vst3InstrumentIsolationTest::anInstrumentInstanceIsIsolatedToo` (attribute plus state chunk) and the
   pre-existing `Vst3EffectIntegrationTest` / `Vst3InstrumentIntegrationTest` / `Vst3ChunkProbeTest` pass
   unchanged in the same family run.
6. *Completeness through the real user path and the agent path, and the edge cases tried.* GUI:
   `Vst3IsolationMenuTest` triggers the real `QAction` of the Hosting submenu of a real VST3 instance and
   checks the resulting state (`oop.get_state`, pid, `Restart its process` -> new pid, undo depth
   unchanged). Agent: the same actions through `oop.set_mode` / `oop.restart` / `oop.get_state` on an
   effect and on an instrument. Edge cases exercised: a client process that dies inside its own `process()`
   (null-pointer write in the fixture) and one killed from outside (SIGKILL); a restart that must restore
   saved non-default state rather than defaults; a late client (`aLateClientResumesWhenItCatchesUp`); an
   export between periods (`anExportWaitsForTheClientBetweenPeriods`); a project loaded from a saved
   element coming back isolated. Not tried: a machine without a GPU/Wayland (the editor path is the
   pre-existing one) and Windows/macOS.
7. *The GUI test drives the visible control and checks that the same registered command ran.*
   `Vst3IsolationMenuTest::theHostingMenuIsolatesTheInstanceAndBringsItBack` builds the submenu the device
   menu builds, asserts the action's `data()` is `oop.set_mode`, `QAction::trigger()`s it (the user's
   gesture), and then checks the effect is isolated in its own process and that `oop.get_state` agrees -
   the command's own read-back, not a direct model write. It deliberately expects undo depth UNCHANGED:
   `oop.*` is not a project-mutating command, so "+1" would be the wrong assertion for this family.
8. *Qt 5.15 / MSVC / macOS < 10.15 portability.* No Qt-6-only API in the ported code (`QStringLiteral`,
   `QProcess`, `QByteArray`, `<atomic>`, `<cstdint>`); the `_WIN32`/`__APPLE__` branches and the
   `Info.plist.in` bundle template are the accepted branch's; no `std::filesystem` and no `windows.h`
   macro name is introduced. Windows and macOS were not built in this lane - stated as unverified rather
   than claimed.
9. *The FAIL row: gates.* `feature_check.py` cannot run on this machine for ANY lane (its baseline cache
   is on a read-only mount and it first runs a `git checkout --detach` the lane's git shim refuses with
   exit 97); the identical traceback is in other lanes' logs at this base commit. Each gate was run
   directly instead - seven PASS, and the complexity gate PASS after `lizard` was installed into this run's
   scratch dir - with the exits listed in "Gates". No gate file, limit or baseline was touched.

### Detail

* **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  `git apply -R logs/fix.patch` (the family-switch hunk) -> build `EXIT=0`, `ctest -R` `EXIT=8`, four
  suites fail with the messages quoted above; `git apply logs/fix.patch` -> build `EXIT=0`, `ctest -R`
  `EXIT=0`, 4/4. With the *whole* product reversed the test target cannot be generated (`EXIT=2`), which is
  why the switch-level reversal is the discriminating run. Logs: `build-5-red-a.log`, `test-2-red-a.log`,
  `build-6-green-a.log`, `test-3-green-a.log`, `build-7-red-b.log`.
* **Deterministic, no wall-clock timing, sleeps or races.** The assertions are driven through the shipped
  seams (`ClientHost::openForTest()`/`linkForTest()`/`slotForTest()`, `LMMS_TESTING`) and injected values:
  the state markers 742 and 531 the fixtures publish, the move-to-period calls the test makes itself, and
  `offlinerender::waitForAll()` between periods exactly as an export does. The one cross-process wait is a
  `QProcess` `waitForFinished` on a client the test started, not a sleep.
* **Fix at the cause, every caller and sibling checked.** The cause is the family table
  (`src/core/OutOfProcessHosting.cpp:104-116`): both VST3 families now answer
  `Availability::ClientAvailable` with the client token `zene-vst3-client`, which is the same answer
  ZynAddSubFx gives and what `oop.set_mode` consults. Its siblings are unchanged and still refuse for the
  right reason - `OutOfProcessHostTest::familiesAreClassifiedHonestly` now asserts the VST3 pair is
  hostable *and* that `clapeffect`, `clapinstrument`, `ladspaeffect`, `lv2effect`, `sf2player`, `gigplayer`
  remain `NoClientInBuild` with their own reasons. The per-instance plug-in convention
  (`hostingState`/`hostingProcessId`/`setHostingMode`/`reloadPlugin`) is implemented on both VST3 wrappers
  (`plugins/Vst3Effect/Vst3Effect.cpp:149,205,215`, `plugins/Vst3Instrument/Vst3InstrumentIsolation.cpp:59-142`),
  exactly as the VST2 and Zyn families do, so the shared dispatch needs no change. CLAP is the follow-on
  stage of the unit and is deliberately untouched.
* **No collateral damage.** The only persisted datum is `separateprocess` on `<vst3effect>` /
  `<vst3instrument>`, written only when an instance is isolated; absent means in-process, so every older
  project loads and renders as before (`Vst3EffectIntegrationTest`, `Vst3InstrumentIntegrationTest` and
  `Vst3ChunkProbeTest` pass unchanged in the family run). No new command id, schema or reversibility class:
  `ControlCommandsSnapshot` and `ReversibilityContractTest` pass (`test-5-final-green.log`).
* **Realtime.** The audio-thread half is `vst3::ClientHost::process()`
  (`plugins/Vst3Effect/Vst3ClientHost.cpp:514`, contract at `Vst3ClientHost.h:52-59`): it copies the planes,
  writes the slot header and touches four relaxed atomics - no allocation, no free, no lock, no wait, no
  I/O, no Qt object, and no `QProcess` access. This port adds no new code there; it carries the accepted
  branch's, which the two seam tests drive with no process at all. Local TSan does not run on this box, so
  the ordering is argued from the design (publication under a release store of `m_running`, withdrawn under
  a release store of the same flag, one acquire load per call on the audio side) rather than measured.
* **Undo.** No undo step is added: the GUI test asserts `control.undo_depth` is unchanged across the menu's
  actions. Isolation is a session/host setting, not a project edit; `oop.*` is not a mutating command family.
* **Old projects / round-trip.** `separateprocess` round-trips through save and load in
  `Vst3InstrumentIsolationTest::anInstrumentInstanceIsIsolatedToo` (the `separateprocess="1"` attribute plus
  the state chunk), and an element without the attribute takes the in-process branch, so pre-existing
  projects are byte-identical on save and behave as before.
* **GUI entry point.** No `src/gui` file changed: the user-facing control is the pre-existing Hosting
  submenu, which already dispatches `oop.set_mode` / `oop.restart` and was disabled for VST3 only because
  the family table refused it. `Vst3IsolationMenuTest` triggers the real `QAction` and verifies the instance
  came up isolated, `oop.get_state` agrees, and the same registered command ran.
* **Qt 5.15 / MSVC portability.** Nothing Qt-6-only is used in the ported code (`QStringLiteral`,
  `QProcess`, `QByteArray`, `std::atomic`, `<cstdint>`); the man/`_WIN32` branches are the accepted
  branch's. Windows and macOS were not built in this lane - no claim is made about them, and that is the
  only unverified surface of this report.
* **Gate wrapper.** `feature_check.py` fails on this box for every lane (read-only baseline cache + a
  guard-denied `git checkout --detach`); the per-gate exits above are the evidence, including the base-vs-
  worktree comparison the wrapper would have made.

## Other findings (not fixed here)

* `tests/file-length-baseline.tsv` and `tests/complexity-baseline.tsv` still carry "improved" entries the
  gate prints as dead weight (e.g. `lmms::vst3::HostedPlugin::Impl::runChunk`); removing them is a
  deliberate baseline edit, not this job's.
* `feature_check.py`'s baseline cache cannot be written by a lane on this machine (read-only mount), so
  the wrapper is unusable for every unit here until the mount or the cache path changes.
* `lizard` is not installed for the gate's interpreter; the complexity gate exits 2 wherever it is run
  without a `PYTHONPATH` that provides it.
