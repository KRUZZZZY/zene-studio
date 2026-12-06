FIXED

# cluster new-p8-110 — a Lanes time unit leaked into sibling timelines

## Finding

`src/core/DawProjectRead.cpp:344-349` (pre-fix numbering) — the `<Arrangement>` walk read
the `timeUnit` attribute of a top-level `<Lanes>` into `state.timeUnit` and parsed the lane
tree, but never put the previous value back:

```cpp
if (child == QLatin1String("Lanes"))
{
    const QString unit = attribute(reader.attributes(), QStringLiteral("timeUnit"));
    if (!unit.isEmpty()) { state.timeUnit = unit; }
    parseLanes(reader, state);
}
```

## Verdict: REAL

- The unit is inherited state, and the reader's own contract says it is inherited **down the
  `<Lanes>` chain**: `src/core/DawProjectReadShared.h:151-152` — "The effective timeUnit,
  inherited down the <Lanes> chain."
- The nested walk already honours that: `src/core/DawProjectReadTracks.cpp:252-266`
  (`parseNestedLanes` saves `state.timeUnit`, applies the nested unit, parses, restores). The
  top-level walk did not, so the value stayed set for **every later sibling of the `<Lanes>`
  element** — the next top-level `<Lanes>`, and the `<TempoAutomation>` /
  `<TimeSignatureAutomation>` siblings of the same `<Arrangement>`.
- The whole-`<TempoAutomation>` unit check reads that leaked value:
  `src/core/DawProjectRead.cpp:132-136` (`automationUnitAccepted` falls back to
  `state.timeUnit` when the element declares no unit), and the notes check reads it at
  `src/core/DawProjectReadTracks.cpp:160` (`parseNotes`). A `<TempoAutomation>` declaring no
  unit beside a `timeUnit="seconds"` `<Lanes>` was therefore refused as seconds; a second
  top-level `<Lanes>` declaring no unit inherited the first one's `milliseconds` and its
  notes were refused.
- Reproduced before the fix: both new cases fail on the unmodified reader with exactly those
  refusals (`logs/test-1-red.log`, `logs/test-4b-reverted.log`).

## Fix (the cause, not the symptom)

`src/core/DawProjectRead.cpp:344-356` — save the unit before applying the element's own one
and restore it after the lane tree, exactly as `parseNestedLanes` does:

```cpp
if (child == QLatin1String("Lanes"))
{
    // The unit this Lanes declares holds for the timelines INSIDE it, as
    // parseNestedLanes does for a nested one: a sibling of this element - the
    // next <Lanes>, a <TempoAutomation> - is not enclosed by it and keeps the
    // document's own unit.
    const QString savedUnit = state.timeUnit;
    const QString unit = attribute(reader.attributes(), QStringLiteral("timeUnit"));
    if (!unit.isEmpty()) { state.timeUnit = unit; }
    parseLanes(reader, state);
    state.timeUnit = savedUnit;
}
```

The comment above `automationUnitAccepted` (`src/core/DawProjectRead.cpp:128-131`) said the
fallback is "the one the enclosing lanes left in state"; after this change no lanes can be
in force there, so it now names the document's own unit and the sibling rule.

Siblings checked (all writers and readers of the value):

- `src/core/DawProjectRead.cpp:353` — the only top-level assignment; now restored.
- `src/core/DawProjectReadTracks.cpp:256/266` — nested assignment already paired with a
  restore; unchanged.
- `src/core/DawProjectReadShared.h:152` — the document default (`beats`); unchanged.
- Readers: `automationUnitAccepted` (`DawProjectRead.cpp:132-136`) and
  `refuseNotesTimeUnit`/`parseNotes` (`DawProjectReadTracks.cpp:110-123,160`) — unchanged;
  they still see the unit in force for the timelines they read.
- `state.currentTrack` needed no change: the top-level walk never writes it, and
  `parseNestedLanes` restores it (`DawProjectReadTracks.cpp:252,265`), so it cannot leak.

No header changed, so no target beyond `zene` and the test binary needed rebuilding (both
rebuilt in every build log below). No command, undo step or audio-thread code touched: this
is the import reader on the control thread (`dawProjectModelFromXml`).

## Regression test

`tests/src/core/DawProjectInterchangeRoundTripTest.cpp:1543-1590`, two new slots in the
existing file for the area:

- `aLanesTimeUnitDoesNotLeakIntoASiblingAutomation()` (line 1548) — `<Lanes
  timeUnit="seconds"/>` followed by a `<TempoAutomation>` that declares no unit: the read
  must succeed and carry the point at beat 1.5 with value 120.
- `aLanesTimeUnitDoesNotLeakIntoASiblingLanes()` (line 1571) — `<Lanes
  timeUnit="milliseconds"/>` followed by a second top-level `<Lanes>` with no unit holding
  one note: the read must succeed with one track, one clip and one note.

### Test matrix

| path | case | covered by |
|---|---|---|
| normal | a `beats` (the document default) automation beside a lanes is read as before | existing `automationPointTimesUseTheTickGridAndCountRounding`, `unknownAutomationChildrenAreSkipped`, `automationPointsAfterOtherContentStillParse` — PASS in `test-2-green.log` |
| failure (the bug) | a unit-declaring lanes leaks into the sibling automation | `aLanesTimeUnitDoesNotLeakIntoASiblingAutomation` |
| failure (the bug) | a unit-declaring lanes leaks into the next sibling lanes | `aLanesTimeUnitDoesNotLeakIntoASiblingLanes` |
| exhaustion | deep nesting past `MaxNesting` still refused through `nestingAllowed`/`parseNestedLanes`, untouched by this change | existing suite; `parseNestedLanes` unchanged |
| reconfiguration | a nested `<Lanes timeUnit=…>` still overrides inside its parent and restores after it | existing `unknownNoteLaneTimeUnitsAreRefused` (outer `milliseconds`, notes inside) — PASS |
| audio thread | none: the reader runs on the control thread during import; no allocation, lock, wait or log added on a render path | diff touches only `src/core/DawProjectRead.cpp` |
| platforms | the test uses `QByteArray`/`QString`/`QXmlStreamReader` only, no Qt-6-only API, no path or timing assumptions | builds as part of the existing `DawProjectInterchangeRoundTripTest` target |

## Commands and exit codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-110.r1/logs/`

RED (test first, product code unmodified):

```
cmake --build …/build --target DawProjectInterchangeRoundTripTest -j4 > …/logs/build-1-red.log 2>&1
  EXIT=0  (build-1-red.log tail: Built target DawProjectInterchangeRoundTripTest)
cd …/build/tests && ctest -R '^DawProjectInterchangeRoundTripTest$' --output-on-failure > …/logs/test-1-red.log 2>&1
  EXIT=8  (stdout "EXIT=8"; test-1-red.log: "Totals: 70 passed, 2 failed"; both new slots FAIL!)
```

GREEN (fix applied):

```
cmake --build …/build --target zene DawProjectInterchangeRoundTripTest -j4 > …/logs/build-2-green.log 2>&1
  EXIT=0
cd …/build/tests && ctest -R '^DawProjectInterchangeRoundTripTest$' --output-on-failure > …/logs/test-2-green.log 2>&1
  EXIT=0  ("100% tests passed out of 1")
cd …/build/tests && ./DawProjectInterchangeRoundTripTest aLanesTimeUnitDoesNotLeakIntoASiblingAutomation aLanesTimeUnitDoesNotLeakIntoASiblingLanes > …/logs/test-3-green-focused.log 2>&1
  EXIT=0  (PASS for both slots, "Totals: 4 passed, 0 failed")
```

Family (`ctest -R 'DawProject'`):

```
cd …/build/tests && ctest -R 'DawProject' --output-on-failure > …/logs/test-4-green-family.log 2>&1
  EXIT=8  — DawProjectInterchangeRoundTripTest PASSED, ControlDawProjectExportLoss PASSED,
            DawProjectDeflateImportTest "Not Run": its binary was not built in this tree.
cmake --build …/build --target DawProjectDeflateImportTest -j4 > …/logs/build-3-deflate.log 2>&1
  EXIT=0
cd …/build/tests && ctest -R 'DawProject' --output-on-failure > …/logs/test-5-green-family.log 2>&1
  EXIT=0  ("100% tests passed out of 3")
```

Step 4b (revert the product change, rebuild, prove the test fails):

```
git diff -- src/core/DawProjectRead.cpp > …/logs/fix.patch            (34 lines)
git apply -R …/logs/fix.patch                                          EXIT=0
cmake --build …/build --target zene DawProjectInterchangeRoundTripTest -j4 > …/logs/build-4b-reverted.log 2>&1
  EXIT=0
cd …/build/tests && ./DawProjectInterchangeRoundTripTest aLanesTimeUnitDoesNotLeakIntoASiblingAutomation aLanesTimeUnitDoesNotLeakIntoASiblingLanes > …/logs/test-4b-reverted.log 2>&1
  EXIT=2  ("Totals: 2 passed, 2 failed"; both new slots FAIL with the leak messages)
git apply …/logs/fix.patch                                             EXIT=0
cmake --build …/build --target zene DawProjectInterchangeRoundTripTest -j4 > …/logs/build-4b-restored.log 2>&1
  EXIT=0
cd …/build/tests && ./DawProjectInterchangeRoundTripTest aLanesTimeUnitDoesNotLeakIntoASiblingAutomation aLanesTimeUnitDoesNotLeakIntoASiblingLanes > …/logs/test-4b-restored.log 2>&1
  EXIT=0  ("Totals: 4 passed, 0 failed")
```

Gates:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py …/kads-new-p8-110 > …/logs/gates-1.log 2>&1
  EXIT=0
  PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
       no-tautology / doc-figures / complexity (no new item in your files) /
       file-length (no new item in your files)
  RESULT: PASS
```

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit
  codes).** Reverted: `build-4b-reverted.log` EXIT=0, `test-4b-reverted.log` EXIT=2 with both
  slots FAIL! and the leaked-unit messages; restored: `build-4b-restored.log` EXIT=0,
  `test-4b-restored.log` EXIT=0. Before the fix existed at all (RED step):
  `build-1-red.log` EXIT=0, `test-1-red.log` EXIT=8 (70 passed, 2 failed).
- **The test is deterministic: no wall-clock timing, sleeps or races.** Both slots are pure
  `dawProjectModelFromXml` calls on literal XML bytes: no clock, no timer, no thread, no
  file, no injected timestamp needed. Assertions are on the model (`tempoPoints`,
  `tracks[0].clips[0].notes`, `report.noteCount`) and one exact tick value (1.5 beats = 72
  ticks, exactly representable on the 48-tick grid).
- **The fix is at the cause and complete: every caller and sibling checked.** The three
  writers of `state.timeUnit` are listed above; the top-level one is now paired with a
  restore (as the nested one already was), the header default is untouched, and both readers
  (`automationUnitAccepted`, `parseNotes`/`refuseNotesTimeUnit`) are unchanged. The nested
  inheritance that must survive still does: `unknownNoteLaneTimeUnitsAreRefused` (outer
  `milliseconds` + notes inside) passes in `test-2-green.log`.
- **No collateral damage.** The writer always emits `timeUnit="beats"` on the outer `<Lanes>`
  (`docs/DAWPROJECT-INTERCHANGE.md:253`) and an explicit `timeUnit` on each automation
  (`:108`), so a document this build exported is read identically: restoring `beats` over
  `beats` is a no-op. Nothing outside the stale value changes — the element's own children
  still see its unit, and the three documents in the family run (`DawProjectDeflateImportTest`,
  `ControlDawProjectExportLoss`, the model round trip) still pass. No limit or check was
  added or relaxed.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable — the verdict is FIXED, and the
  pre-fix code path is quoted above with the failing runs that show it.

## Other findings

- `src/core/DawProjectReadTracks.cpp:281-288` (`parseLanes`) lists eight element names whose
  branch calls `skipElement(reader)`, and then has `else { skipElement(reader); }` for
  everything else: the enumerated branch is dead code. Harmless, not touched here.
- `state.currentTrack` is not saved/restored by the top-level `<Lanes>` walk either, but it
  cannot leak: that walk never writes it, and `parseNestedLanes` always restores it. Not a
  defect; no change made.
