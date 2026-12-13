FALSE-POSITIVE

## Finding

`new-p23-166`: "`MissingDevices::collect` skips an instrument placeholder when
`InstrumentTrack::instrument()` is null, so a completely failed instrument load is never listed in
the notice" (`src/core/MissingDevices.cpp:216` when the patrol ran; `:232` today, the line moved).

The guard the finding points at is real: `src/core/MissingDevices.cpp:232` reads
`if (!it->preservedInstrument().isNull() && it->instrument() != nullptr)`.
It cannot suppress an entry, and the "when" the finding describes is already handled and covered by
a passing test.

## Evidence: the state the guard excludes cannot exist

The finding assumes an instrument load can fail so completely that `instrument()` stays null while
the placeholder survives. In this tree a failed load never leaves a null instrument.

1. `src/core/Instrument.cpp:135-146` - `Instrument::instantiate()` cannot return null. When
   `Plugin::instantiateWithKey()` yields nothing (or something that is not an `Instrument`) it is
   deleted and the function returns `new DummyInstrument(_instrument_track)` (`:141-145`).
2. `include/DummyInstrument.h:70-74` - that fallback's `unavailableReason()` is "the instrument
   plug-in module was not found or could not be created", i.e. it *is* the placeholder the finding
   is about. All four sites that load an instrument node (`src/tracks/InstrumentTrack.cpp:1342`,
   `:1377`, `:1409`, `:1497`) go through `Instrument::instantiate()`, so `m_instrument` is non-null
   after each.
3. `src/tracks/InstrumentTrack.cpp:1423-1431` - `capturePlaceholder()` is the only writer of
   `m_preservedInstrument`, and it assigns the element only when `m_instrument != nullptr`
   (`:1427-1429`). The other two writes (`:1495` in `loadInstrument()`, `:1516` in
   `setInstrumentForTest()`) clear it. A live placeholder therefore implies a live instrument at
   the moment it is captured.
4. `m_instrument` becomes null only in `destroyInstrument()`
   (`src/tracks/InstrumentTrack.cpp:252-258`). Its callers either assign a fresh instrument
   immediately (`:1341-1343`, `:1376-1378`; `loadConvertedInstrument()`'s two failure exits at
   `:1406` and `:1413` return to those same recreations from its callers `:1339` and `:1365`) or
   clear the placeholder in the same breath (`:1494-1495`, `:1515-1516`). The destructor's call at
   `:236` ends the track, and `collect()` walks `song->tracks()` (`src/core/MissingDevices.cpp:228`),
   so it never sees a destroyed track.
5. So `preservedInstrument() != null` implies `instrument() != null` at every point where
   `collect()` runs, and the second conjunct is unreachable-but-harmless defensive code.

The contract says the same thing. `include/MissingDevices.h:40-42` defines a placeholder as "an
instrument or effect the project names but this session could not load (its module or hosted
plug-in binary is absent)"; `:73-75` promises `collect()` returns "[e]very placeholder the session
holds now". In this tree the placeholder is carried by the stand-in instrument object, and the
reason `collect()` reports comes from that object (`src/core/MissingDevices.cpp:235`). Applying the
finding's suggested patch - report whenever `preservedInstrument()` is non-null, "regardless of
`instrument()`" - would dereference that null instrument on `:235`, so the guard is also what keeps
the line the finding wants to widen null-safe.

The save-side sibling `src/tracks/InstrumentTrack.cpp:1210` carries the identical conjunction and is
consistent with it: a track that holds a placeholder has an instrument, and a track without one has
nothing to write back.

## Evidence: the finding's "when" is covered and passes

`tests/src/core/MissingDevicesPreserveTest.cpp:306-338` opens a project that names the native
`kicker` instrument while the module is absent from the pinned plug-in directory (`:308`
`pin(m_without)`; the fixture at `:239-250` copies only the modules that exist, and `m_without` is
the directory left empty). That is a module that cannot be created at all. The test then asserts the
instrument is listed first, with kind/name/format/vendor/track (`:312-320`), and the effect follows
(`:321-323`). Its sibling `:266-273` asserts the same pinned state yields a `DummyInstrument` with a
non-null `preservedInstrument()`.

Run this session (`test-2.log`): 16/16 passed. The log shows the total failure being reported and
then that test passing:

```
QWARN  : MissingDevicesPreserveTest::projectOpenAndGetStateListEachPlaceholder() "The plugin
         \"kicker\" wasn't found or could not be loaded! Reason: \"Plugin not found.\""
PASS   : MissingDevicesPreserveTest::projectOpenAndGetStateListEachPlaceholder()
Totals: 16 passed, 0 failed, 0 skipped, 0 blacklisted, 1536ms
```

## No product change

Nothing under `src/`, `include/` or `plugins/` is touched; the only added file is this report. A
test that constructed the state the guard excludes would need a seam that bypasses
`capturePlaceholder()` and would pass with and without any edit, so it would prove nothing, and
widening the condition as the finding asks would null-dereference
`src/core/MissingDevices.cpp:235`. The honest closure is the code evidence above plus the existing
coverage, which submit_check records as a claim-only closure for independent QA.

## Commands and exit codes

With `LOGS=/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-166.r1/logs`,
`WT=/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-166`,
`BT=$WT/build/tests`. Every build and test was written to a new numbered file in `$LOGS`.

| # | Command (cwd) | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build $WT/build --target MissingDevicesPreserveTest -j4 > $LOGS/build-1.log 2>&1; echo EXIT=$? >> $LOGS/build-1.log` (`$WT`) | 0 | `build-1.log` - `[100%] Built target MissingDevicesPreserveTest` |
| 2 | `ctest -R MissingDevicesPreserveTest --output-on-failure > $LOGS/test-1.log 2>&1; echo EXIT=$? >> $LOGS/test-1.log` (`$BT`) | 0 | `test-1.log` - `1/1 Test #212: MissingDevicesPreserveTest ... Passed 2.60 sec` |
| 3 | `$BT/MissingDevicesPreserveTest -v1 > $LOGS/test-2.log 2>&1; echo EXIT=$? >> $LOGS/test-2.log` (`$BT`) | 0 | `test-2.log` - `Totals: 16 passed, 0 failed, 0 skipped, 0 blacklisted` |
| 4 | `cmake --build $WT/build --target MissingDevicesRound2Test -j4 > $LOGS/build-2.log 2>&1; echo EXIT=$? >> $LOGS/build-2.log` (`$WT`) | 0 | `build-2.log` - `[100%] Built target MissingDevicesRound2Test` |
| 5 | `ctest -R MissingDevices --output-on-failure > $LOGS/test-3.log 2>&1; echo EXIT=$? >> $LOGS/test-3.log` (`$BT`) | 0 | `test-3.log` - `100% tests passed out of 2` (`#212`, `#213`) |
| 6 | `FEATURE_CHECK_LOG_DIR=$LOGS/gates python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $WT > $LOGS/gates-1.log 2>&1; echo EXIT=$? >> $LOGS/gates-1.log` (`$WT`) | 0 | `gates-1.log`, per-gate logs in `$LOGS/gates/` |

Gate table (`gates-1.log`), run before the report commit, so the changed set was empty:

```
feature-check kads-new-p23-166 (base 34b5e30a2, 0 changed files; logs in .../logs/gates)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

## Self-check

**ASK: The regression test FAILS with your product change reverted and PASSES with it (exit
codes).** There is no product change to revert: the verdict is FALSE-POSITIVE, and this report adds
no file under `src/`, `include/` or `plugins/`. The red/green pair that would matter here does not
exist, because a test able to build the excluded state would have to bypass `capturePlaceholder()`
(`src/tracks/InstrumentTrack.cpp:1423-1431`) and would pass before and after any edit. What I did
run is the coverage of the finding's scenario: `test-2.log`, EXIT=0, 16/16 passed, including
`projectOpenAndGetStateListEachPlaceholder` with the log line showing the module could not be
created.

**ASK: The test is deterministic: no wall-clock timing, sleeps or races.** No test was added. The
tests I ran for evidence are deterministic by construction: `projectOpenAndGetStateListEachPlaceholder`
works in a `QTemporaryDir`, pins the plug-in search path with `QDir::setSearchPaths` plus
`getPluginFactory()->discoverPlugins()` (`tests/src/core/MissingDevicesPreserveTest.cpp:178-182`),
and drives `project.open` synchronously (`:309`); no timer, sleep or thread is involved. The
test's own totals line reports `0 skipped`.

**ASK: The fix is at the cause and complete: every caller and sibling of what you changed was
checked and stays consistent.** No code changed, so nothing needs to be brought along. For the
record I walked the callers of the function in the finding: `missingdevices::collect()` is called
from `src/core/ControlCommandsProjectFiles.cpp:55` (`project.open` and `project.get_state` replies)
and `src/gui/MainWindow.cpp:247` (the project-loaded notice), plus tests; all three read the same
predicate, and all three are consistent with the invariant in Evidence point 5. The siblings with
the same conjunction are the save path `src/tracks/InstrumentTrack.cpp:1210` and the placeholder
writer `:1427`; both agree with `collect()`. The other guarded instrument reads
(`src/core/ControlAutomationSupport.cpp:159`, `src/core/ControlCommandsDeviceParams.cpp:231`) use
the same "no instrument, nothing to ask" convention.

**ASK: No collateral damage: old projects and saved data still load as before, and any limit or
check you added does not hit other callers that legitimately exceed it.** No code changed, so
load/save behaviour is unchanged by construction. The family run confirms it in practice:
`ctest -R MissingDevices` passed 2/2 (`test-3.log`, EXIT=0), covering open -> save -> reopen for
native and hosted placeholders and the absence of the notice when every device is present.

**ASK: If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
contract that shows it.** `src/core/Instrument.cpp:141-145` (instantiate never returns null),
`src/tracks/InstrumentTrack.cpp:1427` (the placeholder is only captured with an instrument),
`src/tracks/InstrumentTrack.cpp:252-258` and its callers `:1341`, `:1376`, `:1494-1495`,
`:1515-1516` (a null instrument is always recreated or accompanied by a cleared placeholder), and
the contract in `include/MissingDevices.h:40-42` and `:73-75`.

## Other findings

- Line drift only: the guard is at `src/core/MissingDevices.cpp:232` today, not `:216`.
- Design note, not a defect: if a future change ever lets a failed load leave
  `instrument() == null` while keeping the placeholder, three places must move together -
  `capturePlaceholder()` (`src/tracks/InstrumentTrack.cpp:1423-1431`), the save path (`:1210`) and
  `collect()` plus its reason argument (`src/core/MissingDevices.cpp:232-235`). Until then the
  conjunct cannot lose a notice.
- Realtime, undo and the control-command surface are untouched: no file that runs on the audio
  thread, no undo step and no command was modified, so the `ControlCommandsSnapshot` canary does
  not move.
