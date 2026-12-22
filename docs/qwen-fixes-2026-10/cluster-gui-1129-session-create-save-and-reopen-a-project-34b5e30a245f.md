FIXED

# Cluster gui-1129: sample clip names are lost on save and reopen

Finding: saving a project with a sample clip and reopening it brings the track and
clip back, but the reopened clip's Inspector name is `(untitled)` where the session
had `kick`. Root cause (Luna): `SampleClip` serialisation writes placement, length
and source data but omits the clip name, and its loader never restores one.
Where: `src/core/SampleClip.cpp` (finding line 1032; now 1025-1104).

## Verdict: REAL

- A sample clip really does carry an authored name. `clip.import_file` - the handler
  every arranger/song-editor drop of an audio file goes through
  (`src/gui/ArrangerFileDrop.cpp:114-129` calls it) - names the clip after its source
  file: `clip->setName(file.name);` at `src/core/ControlCommandsClipImportFile.cpp:426`,
  so dropping kick.wav produced a clip called `kick`, exactly as the patrol saw.
- The Inspector renders exactly that field: `m_clipName = new QLabel(clip->name().isEmpty()
  ? tr("(untitled)") : clip->name(), ...)` (`src/gui/shell/InspectorPanel.cpp:385`, live
  refresh at `src/gui/shell/InspectorSections.cpp:215`). `Clip::name()`/`Clip::setName()`
  are the base type's accessors (`include/Clip.h:118`, `src/core/Clip.cpp:875-881`).
- The two sibling clip types already persist the name under the attribute `name`:
  `MidiClip::exportToXML` writes it (`src/tracks/MidiClip.cpp:448`) and
  `MidiClip::loadSettings` reads it (`:511`); `PatternClip::saveSettings` writes it
  (`src/core/PatternClip.cpp:52`) and `PatternClip::loadSettings` reads it (`:76`).
  (`AutomationClip::name()` derives a display name from its target when the base name is
  empty - `src/core/AutomationClip.cpp:1360-1370` - so it is not the same field and was
  left alone.)
- `SampleClip::saveSettings` wrote `pos`, `len`, `muted`, `src`, `off`, `autoresize`,
  `data`, `sample_rate`, `channels`, `srcin`/`srcout`, `lead`, the clip edits, `color`,
  `reversed`, `<fxchain>` and `<loopsource>` - and no `name`; `loadSettings` had no read
  for it. So the name was dropped by the save and could not come back. That is the
  defect the patrol observed, and the QA repro (add a sample, save, New, reopen) is
  exactly the path.

## The fix (one file, `src/core/SampleClip.cpp`)

- Writer, `src/core/SampleClip.cpp:1039`:
  `if (!name().isEmpty()) { _this.setAttribute("name", name()); }` - the base clip's
  authored name, additive: a clip nobody named writes nothing, so every project saved
  before this line serialises byte for byte as it did (the file's `srcin`/`srcout`/`lead`
  rule, applied to the same kind of value).
- Reader, `src/core/SampleClip.cpp:1102`: `setName( _this.attribute( "name" ) );` at the
  top of `loadSettings`, reset-on-absence: an element without the attribute (an older
  project, or a journal checkpoint taken before a rename) loads the clip unnamed, so the
  rename's checkpoint stays a true inverse. `Clip::setName` early-returns when the value
  is unchanged, so loading an unnamed clip emits nothing it did not emit before.
- No header change (both overrides already existed), so nothing else needs rebuilding
  for a declaration change. No control command added, no undo step changed: the name
  rides the Track/clip checkpoint the clip already serialises into.

## Regression test

`tests/src/core/ClipSerialisationTest.cpp` - the existing SampleClip serialisation
file (already in `tests/fork-sources.txt`), two new slots:

- `aNamedSampleClipKeepsItsNameThroughASaveAndReopen` - the patrol's repro at the project
  boundary: `clearProject()`, one sample track + clip with a real WAV, `setName("kick")`,
  `saveProjectFile`, assert the saved `<sampleclip>` carries `name="kick"`, `loadProject`,
  assert the clip that comes back is called `kick`.
- `aSampleClipNameIsWrittenRestoredAndResetOnAbsence` - the element rules: an unnamed clip
  writes no `name`; a named one writes the name (with a quote and a non-ASCII character, so
  escaping is exercised); a restore into a fresh clip takes the name back; a restore from
  the pre-rename element clears it.

Test matrix: normal path (both slots), absence/old-data path (unnamed element writes
nothing, loads unnamed), reconfiguration path (pre-rename checkpoint resets the live
name), exhaustion/limits (none added - the name is free text, so there is no limit to
test; nothing to reject), audio-thread constraints (save/load run on the control thread
only - project save, project load, journal checkpoint; no render-path code touched, and
`setName` is never called from a play handle or a period), supported platforms (only
`QString`/`QDomElement`, no platform API, so this is the same code on every target).

## Commands and exit codes

All logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-create-save-and-reopen-a-project-34b5e30a245f.r1/logs`.

| Step | Command (from the worktree unless stated) | EXIT | Log |
| --- | --- | --- | --- |
| Baselines before the change | `bash tests/file-length-gate.sh --check` | 0 | `gate-file-length-pre.log` |
| Build, RED test | `cmake --build build --target ClipSerialisationTest -j4` | 0 | `build-1.log` |
| RED run (pre-fix product code) | `cd build/tests && ctest -R '^ClipSerialisationTest$' --output-on-failure` | 8 | `test-1-red.log` |
| Build, GREEN | `cmake --build build --target zene ClipSerialisationTest -j4` | 0 | `build-2.log` |
| GREEN run | `cd build/tests && ctest -R '^ClipSerialisationTest$' --output-on-failure` | 0 | `test-2-green.log` |
| GREEN run, verbose | `cd build/tests && ctest -R '^ClipSerialisationTest$' -V` | 0 | `test-3-green-verbose.log` |
| Family targets | `cmake --build build --target SampleClipWindowTest SampleClipSourceSwapTest ClipImportFileTest ClipEffectsTest ClipEditsTest ClipWarpPersistenceTest ProjectOpenIntegrityTest ProjectContainerSaveTest LoopImportWarpTest AudioClipLoopTest SampleClipRecordTeardownTest -j4` | 0 | `build-3-family.log` |
| Family run | `cd build/tests && ctest -R '^(ClipSerialisationTest\|SampleClipWindowTest\|...\|SampleClipRecordTeardownTest)$' --output-on-failure` | 8 | `test-5-family.log` (11 passed; `SampleClipRecordTeardownTest` segfaulted at process exit - see Other findings) |
| Step 4b, write the product diff | `git diff -- src/core/SampleClip.cpp > <logs>/fix.patch` | 0 | - |
| Step 4b, revert it | `git apply -R <logs>/fix.patch` | 0 | - |
| Step 4b, rebuild without the fix | `cmake --build build --target zene ClipSerialisationTest -j4` | 0 | `build-4-red-proof.log` |
| Step 4b, test without the fix | `cd build/tests && ctest -R '^ClipSerialisationTest$' --output-on-failure` | **8** | `test-7-red-proof.log` |
| Step 4b, re-apply the fix | `git apply <logs>/fix.patch` | 0 | - |
| Step 4b, rebuild with it | `cmake --build build --target zene ClipSerialisationTest -j4` | 0 | `build-5-green-proof.log` |
| Step 4b, test with it | `cd build/tests && ctest -R '^ClipSerialisationTest$' -V` | **0** | `test-10-green-proof.log` |
| Family run on the final tree | `cd build/tests && ctest -R '^(ClipSerialisationTest\|...\|AudioClipLoopTest)$' --output-on-failure` | 0 | `test-11-family-final.log` |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-1-feature-check.log` |

RED, verbatim from `test-7-red-proof.log` (fix reverted, test file unchanged):

```
FAIL!  : ClipSerialisationTest::aNamedSampleClipKeepsItsNameThroughASaveAndReopen() Compared values are not the same
FAIL!  : ClipSerialisationTest::aSampleClipNameIsWrittenRestoredAndResetOnAbsence() Compared values are not the same
Totals: 10 passed, 2 failed, 0 skipped, 0 blacklisted, 612ms
```

(`Actual (attributesOf(saved, "sampleclip").value("name")): ""` / `Expected ("kick")` -
the writer emits nothing, which is the defect.)

GREEN, verbatim from `test-10-green-proof.log`:

```
PASS   : ClipSerialisationTest::aNamedSampleClipKeepsItsNameThroughASaveAndReopen()
PASS   : ClipSerialisationTest::aSampleClipNameIsWrittenRestoredAndResetOnAbsence()
Totals: 12 passed, 0 failed, 0 skipped, 0 blacklisted, 579ms
```

## Registration

`src/core/SampleClip.cpp` is upstream-inherited, so this change adds its own row to
`tests/upstream-modifications.txt` (the file is already registered; the row records this
divergence). The test file was already in `tests/fork-sources.txt`. Both manifest files
end with a newline; `fork-sources` and `all-sources-reproduce` gates pass.

## Gates (feature_check.py, `gate-1-feature-check.log`)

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
FEATURE_CHECK_EXIT=0
```

The unpiped exit code is 0 (recorded in the log by the same shell that ran it).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it
  (exit codes).** Reverted (`git apply -R fix.patch`, EXIT 0; rebuild EXIT 0):
  `ctest -R '^ClipSerialisationTest$'` EXIT **8**, "10 passed, 2 failed", both new slots
  named in the failure lines (`test-7-red-proof.log`). Applied (`git apply fix.patch`,
  EXIT 0; rebuild EXIT 0): the same command EXIT **0**, "12 passed, 0 failed"
  (`test-10-green-proof.log`). The test file is identical in both runs - only
  `src/core/SampleClip.cpp` moved, which is what `fix.patch` contains
  (`git diff -- src/core/SampleClip.cpp`).
- **Deterministic: no wall-clock timing, sleeps or races.** The slots have no clock, no
  sleep, no thread and no engine period: they inject the state they test (a fixed name,
  a fixed 4 s 440 Hz WAV written to a `QTemporaryDir`, fixed project file names) and read
  the value back from the serialised element and from the reloaded project. `Engine::init(true)`
  is render-only, so no audio thread adopts what the loader builds. `setName` is driven
  directly, so there is no GUI event loop in the assertion path. The only environment
  dependence is the temp directory path, which no assertion reads.
- **The fix is at the cause and complete: every caller and sibling checked.** Writer and
  reader are the single serialisation pair for this clip type
  (`src/core/SampleClip.cpp:1039`, `:1102`), reached by every path that already reached
  the rest of the clip's state: `Track::saveTrack`/`loadTrack` (`clip->saveState` /
  `restoreState`), the journal's Track/clip checkpoint (`clip->saveState`), and copy
  payloads (`<clipboard>` parent - the name is written there too, as MidiClip's is).
  Siblings are consistent: `MidiClip` (`src/tracks/MidiClip.cpp:448`, `:511`) and
  `PatternClip` (`src/core/PatternClip.cpp:52`, `:76`) already use the attribute `name`
  with a read on absence; `AutomationClip::name()` is a derived display name
  (`src/core/AutomationClip.cpp:1360-1370`) over the same base field and was not changed.
  The value flows into the Inspector (`src/gui/shell/InspectorPanel.cpp:385`) and the
  arranger description, both of which read `Clip::name()`, so nothing downstream needed a
  change. The other path into the same field, `clip.import_file`
  (`src/core/ControlCommandsClipImportFile.cpp:426`), now survives a save because the
  writer picks the name up from the clip.
- **No collateral damage: old projects and saved data load as before, and no limit or
  check was added.** An unnamed clip writes no attribute - the existing I9 slot
  `untrimmedClipSerialisesExactlyAsBefore` compares the attribute set exactly against
  `engineAttributeNames()` ("any OTHER attribute the engine grows still fails the test")
  and still passes, and `wholeProjectWithAWindowRoundTrips` still passes. Loading an
  element without `name` yields empty, which `Clip::setName` treats as a no-op, so an
  old project loads with the same state and the same signals as before. No limit or
  rejection was added, so no legitimate caller can be refused. Family tests on the final
  tree: `ClipSerialisationTest`, `SampleClipWindowTest`, `SampleClipSourceSwapTest`,
  `ClipImportFileTest`, `ClipEffectsTest`, `ClipEditsTest`, `ClipWarpPersistenceTest`,
  `ProjectOpenIntegrityTest`, `ProjectContainerSaveTest`, `LoopImportWarpTest`,
  `AudioClipLoopTest` - 11/11 passed, EXIT 0 (`test-11-family-final.log`). Realtime: no
  audio-thread code touched; save/load run on the control thread and the only allocation
  added is the `QString` copy inside `setName` there.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, and
  the code that proves the defect is `SampleClip::saveSettings`
  (`src/core/SampleClip.cpp:1022-1084` before this change: placement, length, source,
  window, lead, edits, colour, reverse, effects, loop source - no `name`) with the
  sibling contract at `src/tracks/MidiClip.cpp:448`/`:511`.

## Other findings

- `SampleClipRecordTeardownTest` segfaults at **process exit** intermittently: all four
  test slots pass ("Totals: 4 passed, 0 failed"), then ctest reports
  `***Exception: SegFault`. It is not caused by this change - with the product patch
  **reverted** it failed 2 of 5 runs (`test-9-teardown-prefix-repeat.log`: EXIT 0, 0, 0,
  8, 8), and the test never saves, loads or names a clip. Not fixed here; it belongs to
  the recording-teardown owner.
