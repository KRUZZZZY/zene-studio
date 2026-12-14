FIXED

# Cluster new-p12-11 — `comp.select_group` silently comped the union of `tracks` and `group`

Finding (Luna patrol, historical line 187): `groupTracks()` appended the VCA group's edit set to
the explicit `tracks` array, "despite the command describing these as alternatives".

## Verdict: REAL

The two fields are documented as alternatives in three places, and the code merged them:

- `src/core/ControlCommandsCompGroup.cpp:190` (helper contract): "The tracks the arguments name:
  'tracks' ids, or the edit set of VCA group 'group'".
- `src/core/ControlCommandsCompGroup.cpp:447-448` (registered description, before this fix):
  "'tracks', or the edit set of VCA group 'group'".
- `src/core/ControlCommandsCompGroup.cpp:27-28` (file header): "a drum kit's tracks, named directly
  or by a VCA group's edit set".
- `src/core/ControlCommandsCompGroup.cpp:198` at HEAD (before this fix) appended
  `group->editTracks()` to the caller's `tracks` array, so a call naming one track comped every
  track of the group too — a wider edit than either source names, and nothing in the reply said
  which set was written.

The house already treats two alternative source fields this way: `namedKey()` refuses "not both"
(`src/core/ControlCommandsPluginOrganise.cpp:49-54`), and `deviceOwner()` refuses both 'track' and
'channel' (`src/core/ControlCommandsReference.cpp:201-215`, fixed for `reference.copy_devices` in
`docs/qwen-fixes-2026-10/cluster-new-p11-44-port.md`).

## Change

- `src/core/ControlCommandsCompGroup.cpp:198-202` — `groupTracks()` refuses a call that names a
  non-empty `tracks` list *and* `group`, with `ControlErrorKind::InvalidArgs`, before any track is
  resolved, any checkpoint taken or any composite written. An EMPTY `tracks` array names nothing,
  so a client that fills every schema property still has `group` as its one source (unchanged
  behaviour, and it also keeps `{tracks: [], group: n}` working as before).
- `src/core/ControlCommandsCompGroup.cpp:447-449` — the registered description now states the
  contract: "… or the edit set of VCA group 'group', never both …".
- `tests/src/core/RecordToolsTest.cpp:58` (+`VcaGroup.h` include), `:134-137` (slot) and
  `tests/src/core/RecordToolsTestParts1.h:116-158` — regression `aGroupedChoiceNamesOneSource()`.

No header declaration changed. No command id, schema property, reversibility class or undo
mechanism changed; nothing runs on the audio thread (this is a control-thread argument check).

## Evidence

Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-11`
Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-11.r1/logs`
(L = that log folder; every command below was run from the worktree unless it starts in `build/tests`.)

### RED — test fails on the original product code

1. First RED run (product code untouched, `ctest`):
   `cmake --build build --target RecordToolsTest -j4 > L/build-1-red.log 2>&1` → EXIT=0
   (`[100%] Built target RecordToolsTest`)
   `cd build/tests && ctest -R RecordToolsTest --output-on-failure > L/test-1-red.log 2>&1` → EXIT=8
   ```
   FAIL!  : RecordToolsTest::aGroupedChoiceNamesOneSource() Compared values are not the same
      Actual   (both.errorKind)               : 0
      Expected (ControlErrorKind::InvalidArgs): 3
   ```
2. Final RED/GREEN cycle, against the committed product diff
   (`fix.patch` = `git diff <commit>^ <commit> -- src/core/ControlCommandsCompGroup.cpp`, 36 lines):
   `git diff 22b04de774^ 22b04de774 -- src/core/ControlCommandsCompGroup.cpp > L/fix.patch` → PATCH_WRITE_EXIT=0
   `git apply -R L/fix.patch` → REVERSE_APPLY_EXIT=0 (`git diff --stat` then showed the product file back to its pre-fix form)
   `cmake --build build --target zene RecordToolsTest -j4 > L/build-16-red-boundary.log 2>&1` → BUILD_EXIT=0
   `cd build/tests && ./RecordToolsTest aGroupedChoiceNamesOneSource > L/test-16-red-boundary.log 2>&1` → TEST_EXIT=1
   ```
   FAIL!  : RecordToolsTest::aGroupedChoiceNamesOneSource() Compared values are not the same
      Actual   (both.errorKind)               : 0
      Expected (ControlErrorKind::InvalidArgs): 3
      Loc: [../../tests/src/core/RecordToolsTestParts1.h(131)]
   ```
   `git apply L/fix.patch` → APPLY_EXIT=0
   `cmake --build build --target zene RecordToolsTest -j4 > L/build-17-green-restored.log 2>&1` → BUILD_EXIT=0
   `cd build/tests && ./RecordToolsTest aGroupedChoiceNamesOneSource > L/test-17-green-restored.log 2>&1` → TEST_EXIT=0
   ```
   PASS   : RecordToolsTest::aGroupedChoiceNamesOneSource()
   Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 115ms
   ```
Note: the same test passed with the fix before that cycle (`L/test-12-green-boundary.log` → TEST_EXIT=0),
and an earlier, shorter version of it produced the same RED/GREEN pair (`L/test-8-red-final.log` → TEST_EXIT=1,
`L/test-9-green-final.log` → TEST_EXIT=0).

### Family run (`ctest -R`, from `build/tests`)

`cmake --build build --target TakeLaneCompTest ControlVcaCommandsTest ControlVcaEditGroupsTest MixerToolsTest -j4 > L/build-5-family.log 2>&1` → EXIT=0
`ctest -R "RecordToolsTest|TakeLaneCompTest|ControlVcaEditGroupsTest|ControlVcaCommandsTest|MixerToolsTest|ControlCommandsSnapshot" --output-on-failure > L/test-18-family-final2.log 2>&1` → EXIT=8
- Passed: TakeLaneCompTest (256), ControlVcaCommandsTest (292), ControlVcaEditGroupsTest (293),
  MixerToolsTest (345), ControlCommandsSnapshot (982).
- RecordToolsTest (352) failed on ONE test, and it is not this change:
  `FAIL! : RecordToolsTest::theRemainingRecordTime() 'left.ok' returned FALSE. (cannot measure the
  volume holding '/home/kruzzzzy/Documents/Zene Studio')`. It failed the same way in the first RED
  run, before any product change (`L/test-1-red.log`), and on its own:
  `cd build/tests && ./RecordToolsTest theRemainingRecordTime > L/test-11-remaining-pre-existing.log 2>&1` → TEST_EXIT=1,
  `ls -d "/home/kruzzzzy/Documents/Zene Studio"` → LS_EXIT=2 (the default take directory does not
  exist on this box). Every other RecordToolsTest slot passes, `aGroupedChoiceNamesOneSource()` included.

### Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > L/gates-4-final.log 2>&1` → EXIT=0
```
feature-check kads-new-p12-11 (base 3436a808b, 5 changed files)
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

## Self-check

Ask: *the regression test FAILS with the product change reverted and PASSES with it (exit codes)* —
answered above: TEST_EXIT=1 with the product diff reverse-applied (`L/test-16-red-boundary.log`,
BUILD_EXIT=0 before it), TEST_EXIT=0 restored (`L/test-17-green-restored.log`, BUILD_EXIT=0).

Ask: *the test is deterministic; name the seam* — it uses no clock, no sleep and no thread: one
VCA group built through `Mixer::createVcaGroup`/`VcaGroup::addEditTrack`, two `SampleTrack`s with
fixed take lanes (0..384 / 192..384), and fixed ticks (0, 384, lane 0). The only state read back is
the composite segment count and `control.undo_depth`.

Ask: *the fix is at the cause and complete; every caller and sibling checked* —
- `groupTracks()` has exactly one caller, `selectGroup()` (`ControlCommandsCompGroup.cpp:219`, call at `:223`),
  which is the whole `comp.select_group` handler; the check runs before the validation loop, so
  nothing is read or written on the refused path.
- Sibling comp commands: the argument schemas of the whole `comp.*` family, read from the captured
  binary surface (`tools/mcp-zene-control/zene_control/commands_snapshot.json`), show that
  `comp.select_group` is the ONLY one with two source fields:
  `comp.assign` (clip, lane), `comp.audition` (track, lane), `comp.cycle` (track, direction, tick),
  `comp.get_state` (track), `comp.lane_add` (track, name), `comp.lane_list` (track),
  `comp.lane_remove` (track, lane), `comp.move_edge` (track, tick, to),
  `comp.play_all_takes` (track, enabled), `comp.rebuild` (track, begin, end),
  `comp.select` (track, begin, end, lane, srcpos), `comp.split_passes` (clip),
  `comp.take_select` (clip, lane) — each names its set with ONE field, so none can name two
  sources and none needs the check.
- House siblings with two alternative source fields, both already refusing "both":
  `src/core/ControlCommandsPluginOrganise.cpp:49-54` (`device`/`key`) and
  `src/core/ControlCommandsReference.cpp:201-215` (`track`/`channel`).
- Callers of the command: `src/gui/shell/ShellCommandMenus.cpp:280` sends only `tracks`, so the GUI
  path is untouched; no other caller in the tree sends `group` (only tests and the generated MCP
  surface, which forwards exactly what a client supplies).
- Sibling command in the changed file that still lets one source win:
  `src/core/ControlCommandsMixerStrip.cpp:99-115` (`channels` vs `all`) — a different command,
  deliberately NOT changed here; listed under Other findings.

Ask: *no collateral damage; a check must not reject legitimate callers* — the check only fires when
a non-empty `tracks` list is sent together with `group`, which is exactly the ambiguous call that
used to be silently widened. `tracks`-only and `group`-only behave as before (the existing
`oneCompChoiceOnSeveralTracks` and the group-only leg of the new test). An explicitly empty
`tracks` beside `group` still comps the group's set, and the new test asserts that directly.
No serialization changed: the fix adds no field to `<takelanes>`
and reads no project file, so saved projects load exactly as before (the diff touches only the
argument check and one description string).

Ask: *each edit is ONE undo step, honest reversibility class* — no command id or reversibility row
changed (`comp.select_group` stays `RC::TrueInverse`,
`src/core/ControlReversibilityTableDevices.cpp:229`). The test asserts `control.undo_depth` is
unchanged across the refused call (no phantom step) and that the group-only edit is exactly +1 and
one `control.undo` restores it.

Ask: *nothing added runs on the audio thread* — the added lines are in a control-command handler
(arguments and mixer group lookup), reached only from `ControlRegistry::invoke`; no audio-path
function, no allocation on the render thread, no new locking.

Ask: *old projects and new data round-trip* — no format change (see above); the fix is an argument
check on one command.

Ask: *verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE* — the line that merged the lists
(`ControlCommandsCompGroup.cpp:198` at HEAD) was present on this branch and the RED run
proved the union in behaviour (`both.errorKind` 0 = success).

## Other findings

1. `src/core/ControlCommandsMixerStrip.cpp:99-115` — `namedChannels()` lets `all` shadow an explicit
   `channels` list instead of refusing a call that names both (the same shape as the
   `reference.copy_devices` defect fixed in `cluster-new-p11-44-port.md`). Not touched here: a
   different command, outside this finding.
2. `RecordToolsTest::theRemainingRecordTime()` fails on this box for an environment reason:
   the default take directory `/home/kruzzzzy/Documents/Zene Studio` does not exist
   (`L/test-11-remaining-pre-existing.log`, LS_EXIT=2). Pre-existing; the test was not changed.
3. `tools/mcp-zene-control/zene_control/commands_snapshot.json:7803` still carries the old
   `comp.select_group` description. It is a captured instance list (id sets are what
   `ControlCommandsSnapshot` compares, in both directions, and that test passes); regenerating it
   would embed this machine's binary sha256 and lane head, so it is left for the snapshot owner —
   the same choice the precedent lane (`cluster-new-p11-44-port`) made.
