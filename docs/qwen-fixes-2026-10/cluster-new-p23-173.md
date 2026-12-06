FALSE-POSITIVE

# cluster new-p23-173: "hardware menu reads the first channel of hardware_get instead of the requested one"

new-p23-173: FALSE-POSITIVE

## The claim

`src/gui/MixerHardwareMenu.cpp` (historically :102, now :136) takes a channel's hardware side from
the first entry of `mixer.hardware_get`'s `channels` array:

```cpp
134:	const QJsonObject all = read(QStringLiteral("mixer.hardware_get"), {{QStringLiteral("channel"), channelId}});
135:	const QJsonArray channels = all.value(QStringLiteral("channels")).toArray();
136:	const QJsonObject state = channels.isEmpty() ? QJsonObject() : channels.at(0).toObject();
```

The finding says that is only right when the requested channel happens to be first, and asks for a
lookup by channel id. Its own precondition is "hardware_get's `channels` array contains more than one
entry".

## Why it is not real

The precondition cannot occur through this caller, and index 0 is the requested channel by
construction:

1. The menu always pins the channel it wants: `src/gui/MixerHardwareMenu.cpp:134` passes
   `{"channel": channelId}` on every build of the submenu. There is no unpinned read anywhere in the
   GUI (`hardware_get` appears in `src/gui/` only at that line).
2. A pinned read appends exactly **one** entry. `src/core/ControlCommandsHardwareIo.cpp:240-245`:
   `if (args.contains("channel")) { ... resolveMixerChannel(...); channels.append(channelJson(*channel, ...)); }`.
   The loop that appends every channel is the `else` branch, `ControlCommandsHardwareIo.cpp:247-250`,
   reached only when `channel` is absent. The reply's own description states the same contract:
   "Every channel's hardware side ('channel' for one)" (`ControlCommandsHardwareIo.cpp:284-287`,
   mirrored in `tools/mcp-zene-control/zene_control/commands_snapshot.json`).
3. The channel is resolved **by id, not by position**: `src/core/ControlMixerSupport.cpp:50-78`
   (`candidate->id() == wanted`, with the comment that there is deliberately no positional
   fallback). The appended entry carries `channel: channelIdOf(&channel)`
   (`ControlCommandsHardwareIo.cpp:223`, `src/core/ControlVocabulary.cpp:173-176`), i.e. the same
   `ch-<n>` the menu asked for. So when the array has one entry, that entry is the requested
   channel's, whatever the mixer's ordering.
4. Every caller passes that id: `src/gui/MixerChannelView.cpp:539`
   (`addHardwareMenu(contextMenu, control::channelIdOf(mixerChannel()))`),
   `src/gui/MixerModeBar.cpp:258-261` (`channelIdOf(Engine::mixer()->mixerChannel(0))` for the master
   menu), and the two GUI tests (`tests/src/gui/MixerWindowsTest.cpp:333,345,376`,
   `tests/src/gui/RealtimeExportMenuTest.cpp:113,141`).
5. For an id that names no live channel the handler returns the typed `not_found` refusal instead of
   an array (`ControlMixerSupport.cpp:81-87`), so `channels` is then empty and the menu shows the
   untouched defaults — not another channel's state.

The suggested change (find the entry whose `channel` equals `channelId`) would be a lookup that always
finds index 0: unreachable code that no test could distinguish from today's line, which is why this
report makes no product change rather than an unprovable one. This is a confirmed-not-a-defect
verdict, not "already fixed": the pinned read and the single-entry append have been in
`ControlCommandsHardwareIo.cpp` since the command first landed (`git log -S 'channels.at(0)'` and the
introducing commit `009f591b27`'s copy of both files show the same pinned call and the same
`if (args.contains("channel"))` branch), so there was no earlier defect to have been repaired.

## The pattern is already covered by an existing check (demonstrated, not claimed)

`tests/src/gui/MixerWindowsTest.cpp:330-348` (`theHardwareMenuOffersTheOutputsAndSwitchesTheRoute`)
builds the real menu for `m_ch[1]` (`channelIdOf(mixerChannel(1))`, `:157`), sets that channel's
hardware output to "None" through the menu action, rebuilds the menu and asserts that "None" is
checked and "Default" is not. If the menu ever read a *different* channel's entry, the rebuilt menu
would show the master's default route and that assertion would fail.

I proved that by injecting the finding's failure mode into the product file for one build — dropping
the pinned `{"channel", channelId}` argument at `MixerHardwareMenu.cpp:134`, so the reply holds every
channel and `at(0)` is the master — and running the existing test:

```
FAIL!  : MixerWindowsTest::theHardwareMenuOffersTheOutputsAndSwitchesTheRoute() 'menuAction(&again,
  {QStringLiteral("Hardware I/O"), QStringLiteral("Output"), QStringLiteral("None")})->isChecked()'
  returned FALSE. ()
   Loc: [../../tests/src/gui/MixerWindowsTest.cpp(346)]
0% tests passed, 1 tests failed out of 1
```

(log `test-2-injected-defect.log`, `EXIT=8`). The file was then restored from a byte copy and its
hash re-checked (`sha256 60a1a53d25e8a44508ad3d5406903b463283144b3cde3a0abece41278050dc45`, identical
before and after; `git status --short` empty), rebuilt and rerun green (`test-3-restored-family.log`,
`EXIT=0`). So the regression target for this pattern already exists and is proven to react.

No test is added for the suggested defensive lookup: on this code it would pass with and without the
lookup, which is the "test that proves nothing" a reviewer sends back.

## Commands run (EXIT codes as seen this session)

Log folder = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-173.r1/logs`.

- Baseline gates on the untouched tree:
  `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> >
  logs/feature-check-0-baseline.log 2>&1; echo EXIT=$?` -> `EXIT=0`, `RESULT: PASS`.
- Build the existing area test:
  `cmake --build build --target MixerWindowsTest -j4 > logs/build-1-mixerwindows.log 2>&1;
  echo EXIT=$?` -> `EXIT=0`.
- Run it on the unmodified code:
  `cd build/tests && ctest -R '^MixerWindowsTest$' --output-on-failure >
  logs/test-1-mixerwindows.log 2>&1; echo EXIT=$?` -> `EXIT=0` (`1/1 Test #566: MixerWindowsTest ...
  Passed 4.36 sec`).
- Inject the defect (pin removed at `MixerHardwareMenu.cpp:134`), rebuild:
  `cmake --build build --target MixerWindowsTest -j4 > logs/build-2-injected-defect.log 2>&1;
  echo EXIT=$?` -> `EXIT=0`.
- Run the existing test against the injected defect:
  `cd build/tests && ctest -R '^MixerWindowsTest$' --output-on-failure >
  logs/test-2-injected-defect.log 2>&1; echo EXIT=$?` -> `EXIT=8` (1 test failed, `FAIL!` at
  `tests/src/gui/MixerWindowsTest.cpp(346)`).
- Restore the product file (`cp` from the byte copy), verify
  `sha256sum src/gui/MixerHardwareMenu.cpp` -> `60a1a53d...50dc45` and `git status --short` -> empty.
- Rebuild the restored code and the sibling menu test:
  `cmake --build build --target MixerWindowsTest RealtimeExportMenuTest -j4 >
  logs/build-3-restored.log 2>&1; echo EXIT=$?` -> `EXIT=0`.
- Run the family:
  `cd build/tests && ctest -R '^(MixerWindowsTest|RealtimeExportMenuTest)$' --output-on-failure >
  logs/test-3-restored-family.log 2>&1; echo EXIT=$?` -> `EXIT=0`
  (`100% tests passed out of 2`).

## Gate table

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> >
logs/feature-check-1-final.log 2>&1; echo EXIT=$?` -> `EXIT=0`, copied from the log:

```
feature-check kads-new-p23-173 (base 8e48d6bd3, 1 changed files; logs in .../build/feature-check)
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

The one changed file at that point was this report; the gates that ratchet complexity and file length
have nothing new to compare, because no product, test or list file changed.

## Completion check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-173 >
logs/submit-1.log 2>&1; echo EXIT=$?` -> `EXIT=0`, copied from the log:

```
PRE-SUBMIT CHECK for new-p23-173
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p23-173.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
ASK (answer each in the report's 'Self-check' section, with the evidence):
  ?     The regression test FAILS with your product change reverted and PASSES with it (exit codes).
  ?     The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).
  ?     The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.
  ?     No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.
  ?     If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.
RESULT: PASS - submit
```

The five ASK items are answered, in order, in the `## Self-check` section below.

## Self-check

- *The regression test FAILS with the product change reverted and PASSES with it (exit codes):* not
  applicable, and stated as such rather than faked: no product file is changed, so there is no fix to
  revert. The comparable demonstration is the injected-defect experiment above — the **existing**
  test fails (`EXIT=8`, `MixerWindowsTest.cpp(346)`) when the finding's failure mode is simulated and
  passes (`EXIT=0`) with the product code as shipped. A test for the proposed id lookup would pass
  both ways on this code (single-entry reply), so it would prove nothing and is not added.
- *The test is deterministic:* the experiment injects a code path, not a clock or a race; the
  existing test drives the real `QMenu` actions against the real `ControlRegistry` at
  `QT_QPA_PLATFORM=offscreen`, with no sleeps and no timing assertions (its own assertions are about
  `QAction::isChecked()` after the route is changed through the menu).
- *The fix is at the cause and complete; every caller and sibling checked:* no fix, and every caller
  of `addHardwareMenu` (`MixerChannelView.cpp:539`, `MixerModeBar.cpp:258-261`) plus both test
  callers were read and all pass an id produced by `control::channelIdOf`. The sibling read in the
  same function — `cueSendMenu(hardware, channelId, all.value("cues")...)` — uses the reply's global
  `cues` array and is likewise independent of the per-channel entry. The other `at(0)`/`[0]` readers
  of this reply are tests (`tests/src/core/ImportTrackIoTest.cpp:79-84`,
  `tests/control-hardware-io.py:67-69`) and pin the same single-entry contract.
- *No collateral damage:* no file under `src/`, `include/` or `plugins/` changed — `git status --short`
  listed only this report before the commit and `git diff` is empty; save/load, undo, the DSP path and
  the command schemas are untouched, so old projects load exactly as before.
- *FALSE-POSITIVE evidence:* `src/gui/MixerHardwareMenu.cpp:134` (always pins `channel`) +
  `src/core/ControlCommandsHardwareIo.cpp:240-245` (pinned read appends exactly one entry; the
  every-channel loop is the `else` at `:247-250`) + `src/core/ControlMixerSupport.cpp:50-78`
  (resolution by id, no positional fallback) + the existing check
  `tests/src/gui/MixerWindowsTest.cpp:330-348` proven to fail on the finding's failure mode.

## Other findings

- `mixer.hardware_get`'s result schema declares `channels` as an unconstrained array, and only the
  prose description says "'channel' for one". Recording the cardinality (one entry when `channel` is
  given) in the description or schema would make this class of finding decidable from the contract
  alone, but it changes the registered command text and therefore
  `tools/mcp-zene-control/zene_control/commands_snapshot.json`; that is a command-surface edit, not
  part of a bug fix, so it is left out of this unit.
- Nothing else noticed in the files read for this verdict.
