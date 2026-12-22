FIXED

# Cluster new-p8-95: a missing coalescing target became `"0"`

## Decision: REAL

The finding said a coalescing row's optional target argument, when a call omits it, is converted as if
it were the number 0, so "absent" and "the supplied value `0`" name the same target. That is what the
code did, and one command can reach it with a valid call.

- `src/core/ControlUndoCoalescing.cpp:105-108` documents the contract: *"An argument a call did not
  supply contributes an empty field, which keeps the field positions stable"*, and the example in that
  comment is `"ch-1::0"` vs `"ch-1::1"`.
- `src/core/ControlUndoCoalescing.cpp:113-114` (before this fix) broke it:
  `key += QLatin1Char(':'); const QJsonValue value = args.value(name); key += value.isString() ? value.toString() : QString::number(value.toDouble());`.
  `QJsonObject::value` answers `QJsonValue::Undefined` for a key that is not there, and
  `QJsonValue::toDouble()` returns its `defaultValue` — 0 — for anything whose `type()` is not Double
  (Qt 6 docs, `qjsonvalue.html#toDouble`: *"If type() is not Double, the defaultValue will be
  returned"*, default 0). Measured this session against the box's Qt 6.12.0: a standalone program
  printing `QJsonObject{}.value("nope").toDouble()` gave `0`, i.e. `QString::number(...)` wrote `"0"`
  for a field the comment promises to leave empty.
- It is reachable from a VALID call. `plugin.param_set`'s args schema declares `target`, `plugin`,
  `name`, `index`, `value`, but only requires `target`, `plugin`, `value`
  (`src/core/ControlCommandsPluginParams.cpp:233-239`), because a parameter is addressed by `name` OR
  by `index`, and `controlResolveParameterIn` prefers the index when one is given
  (`src/core/ControlDeviceSupport.cpp:460-465`). Every call therefore omits one of the two declared
  coalescing targets. Measured on the unpatched product code
  (`logs/test-2.log`, `logs/test-9.log`):

  ```
  FAIL!  : UndoBoundsTest::anAbsentCoalescingTargetIsNotTheValueZero() 'paramKey(byIndex) != paramKey(namedZero)' returned FALSE.
  (plugin.param_set:ch-1:fx-2:0:0 is BOTH the index-addressed and the name-addressed key)
  ```

  A call that addresses the parameter at index 0 (`{target:"ch-1", plugin:"fx-2", index:0, value:0.5}`,
  `name` absent) and a call that addresses the parameter literally NAMED `"0"`
  (`{…, name:"0", value:0.5}`, `index` absent) produced one key, so the coalescing rule merged two
  different parameters into one undo step: one `control.undo` restores only the first call's
  checkpoint and the second parameter stays changed. Narrow (it needs a parameter named `"0"`), but
  real, and the code contradicted its own documented contract.

### The fix (at the cause, one place)

`src/core/ControlUndoCoalescing.cpp:115-124`: a declared target the call did not supply now leaves the
field EMPTY, before any conversion:

```cpp
const QJsonValue value = args.value(name);
if (value.isUndefined()) { continue; }          // the ':' is already there: an empty field
key += value.isString() ? value.toString() : QString::number(value.toDouble());
```

Nothing else changed. Present values are converted exactly as before (`isString()` → the string, else
`QString::number(toDouble())`), so `index: 0` is still `"0"` and two indexes never merge.

### Siblings and callers checked

- The other coalescing rows cannot reach the defect, because their targets are REQUIRED arguments and
  schema validation rejects a call without them (`ControlRegistry.cpp:251` validates before the
  handler): `clip.move` / `clip.resize` (`clip` required, `src/core/ControlCommandsClip.cpp:182-184`,
  `259-261`), `mixer.set_volume` (`channel`, `volume`, `src/core/ControlCommandsMixer.cpp:171-175`),
  `rack.macro_set` (`channel`, `macro`, `value`, `src/core/ControlCommandsRackMacros.cpp:449-453`),
  `chord.set` (`pos`, `chord`, `src/core/ControlChordSupport.cpp:197-206`).
- `rack.macro_set_pair` is a coalescing WRAPPER: its run is decided on the nested call's arguments
  (`src/core/ControlRegistryRecords.cpp:70-81` passes `held[0].command` / `held[0].args`), and
  `rack.macro_set` requires both its targets — unaffected.
- Both paths into the rule use this one function: `ControlRegistry::runHandler`
  (`src/core/ControlRegistry.cpp:553`, `coalesceStepOf`) and the wrapper path
  (`ControlRegistryRecords.cpp:76`). One fix covers both; the header declares the same contract and
  needed no change (`include/ControlUndoCoalescing.h:109-113`).
- The key is derived per call and never persisted (no project file, journal, record or reply carries
  it), so saved data cannot be affected by the new field value.

## Regression test

`tests/src/core/UndoBoundsTest.cpp` (the existing test for this area, registered ctest `UndoBoundsTest`):

- `anAbsentCoalescingTargetIsNotTheValueZero` — the defect. An index-addressed call and a call naming
  the parameter `"0"` must not share a key (`QVERIFY2`), the absent field must be empty and the
  supplied one itself (`QCOMPARE` on `plugin.param_set:ch-1:fx-2::0` and
  `plugin.param_set:ch-1:fx-2:0:`), and two supplied indexes must stay distinct.
- `aNameAddressedRunKeepsOneKey` — the other half: a name-addressed drag (what the modular surface
  sends, `docs/050-features/Q050-059.1.md`) keeps ONE key across frames, and a command that does not
  coalesce (`dsp.get_state`, `src/core/ControlReversibilityTablePassive.cpp:308`) or an unknown id
  still has NO key.
- New helper `paramKey(args)` (one line, CCN 1) keeps both slots small.

### Test matrix

| path | how it is covered |
|---|---|
| normal path | `aNameAddressedRunKeepsOneKey`: same target, two frames of one drag → one key; present values unchanged |
| failure path (the bug) | `anAbsentCoalescingTargetIsNotTheValueZero`: absent `name` vs supplied `"0"`, absent `index` vs supplied `0`, plus the exact expected key strings |
| exhaustion / bounds | not applicable: `coalescingKey` has no cap or budget, and the journal's caps are untouched (the cap/eviction slots in `UndoBoundsTest` still pass, `logs/test-10.log`) |
| reconfiguration | `control.set_undo_coalescing` / `control.set_undo_depth` change the window and caps, never a key; the window slots and `ReversibilityContractTest` pass |
| audio thread | `coalescingKey` runs in `ControlRegistry::runHandler` on the dispatch thread, never from process/render code; the fix adds one branch and no allocation beyond the `QString` appends the function already did |
| supported platforms | Qt Core only; `QJsonValue::isUndefined()` exists in Qt 5.15 and Qt 6, no POSIX-only code, no Qt-6-only API |

## Commands run (copied from the logs; `EXIT` is the shell's, unpiped)

Log folder `LOGS=/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-95.r1/logs`, worktree
`WT=/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-95`.

Baseline, before any edit:

```
cmake --build build -j4 --target UndoBoundsTest > $LOGS/build-1.log 2>&1; echo EXIT=$?   # EXIT=0
cd build/tests && ctest -R UndoBoundsTest --output-on-failure > $LOGS/test-1.log 2>&1      # EXIT=0 (1/1 Passed)
```

RED — the test alone, product code unchanged:

```
cmake --build build -j4 --target UndoBoundsTest > $LOGS/build-2.log 2>&1                  # EXIT=0
cd build/tests && ctest -R UndoBoundsTest --output-on-failure > $LOGS/test-2.log 2>&1     # EXIT=8
#   FAIL! : anAbsentCoalescingTargetIsNotTheValueZero() …
#   (plugin.param_set:ch-1:fx-2:0:0 is BOTH the index-addressed and the name-addressed key)
```

GREEN — fix applied:

```
cmake --build build -j4 --target UndoBoundsTest > $LOGS/build-3.log 2>&1                  # EXIT=0
cd build/tests && ctest -R UndoBoundsTest --output-on-failure > $LOGS/test-3.log 2>&1     # EXIT=0
cmake --build build -j4 --target zene > $LOGS/build-4.log 2>&1                            # EXIT=0
cd build/tests && ctest -R "Undo|Reversib|RackMacro|Chord|ClipEffect|NoteEditRange" \
    --output-on-failure > $LOGS/test-4.log 2>&1                                           # EXIT=8 (see note)
cmake --build build -j4 --target ReversibilityContractTest RackMacrosTest ControlChordCommandsTest \
    NoteEditRangeTest ClipEffectsTest UndoHonestyTest > $LOGS/build-5.log 2>&1            # EXIT=0
cd build/tests && ctest -R "^(UndoBoundsTest|ReversibilityContractTest|RackMacrosTest|ControlChordCommandsTest|NoteEditRangeTest|ClipEffectsTest|UndoHonestyTest|ControlChordProgression)$" \
    --output-on-failure > $LOGS/test-5.log 2>&1                                           # EXIT=0 (8/8 Passed)
```

`logs/test-4.log` is the whole 35-test regex family in one go, on a tree where 31 of those binaries were
never built (`***Not Run`, "Could not find executable"), and it also caught
`ControlUndoStructuralTranscript` / `ControlReversibilityTranscript` failing at
`plugin.load` ("the LADSPA host plugin 'ladspaeffect' is not in this build") before any coalescing
assertion ran. Those two are environmental and not this change: the same two tests PASS in
`logs/test-7.log` (fix REVERTED) and in `logs/test-8.log` (fix applied). The 8 tests whose binaries
exist are in `logs/test-5.log` and `logs/test-10.log`; both are 100% passed.

### 4b — the test proves the bug (final patch, `logs/fix.patch`)

```
git diff -- src/core/ControlUndoCoalescing.cpp > $LOGS/fix.patch                         # EXIT=0
git apply -R $LOGS/fix.patch                                                             # EXIT=0
cmake --build build -j4 --target zene UndoBoundsTest > $LOGS/build-8.log 2>&1            # EXIT=0
cd build/tests && ctest -R "^UndoBoundsTest$" --output-on-failure > $LOGS/test-9.log 2>&1 # EXIT=8
#   FAIL! : anAbsentCoalescingTargetIsNotTheValueZero() … plugin.param_set:ch-1:fx-2:0:0 …
git apply $LOGS/fix.patch                                                                # EXIT=0
cmake --build build -j4 --target zene UndoBoundsTest > $LOGS/build-9.log 2>&1            # EXIT=0
cd build/tests && ctest -R "^(UndoBoundsTest|ReversibilityContractTest|RackMacrosTest|ControlChordCommandsTest|NoteEditRangeTest|ClipEffectsTest|UndoHonestyTest|ControlChordProgression)$" \
    --output-on-failure > $LOGS/test-10.log 2>&1                                         # EXIT=0 (8/8 Passed)
```

(`logs/4b-commands.log` records the two `git` exit codes: `git diff EXIT=0`, `git apply -R EXIT=0`,
`git apply EXIT=0`.)

### Gates

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $WT > $LOGS/gates-2.log 2>&1  # EXIT=0
```

```
feature-check kads-new-p8-95 (base 8e48d6bd3, 2 changed files)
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

Registration: no new product file (both changed files are already in `tests/fork-sources.txt` —
`src/core/ControlUndoCoalescing.cpp` at line 2114; the test tree is registered as "tests (allowed)"),
so neither list file changed.

## Self-check

Completion check (`logs/submit-1.log`, committed as this report's first revision):

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py $WT new-p8-95   # EXIT=0
PRE-SUBMIT CHECK for new-p8-95
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p8-95.md
  PASS  tests added or changed - tests/src/core/UndoBoundsTest.cpp
  PASS  gates (feature_check.py)
RESULT: PASS - submit
```

The five ASK items that check printed, answered in order:

1. **The regression test FAILS with the product change reverted and PASSES with it.**
   Reverted (`git apply -R logs/fix.patch`, EXIT=0, rebuilt EXIT=0, `logs/test-9.log`): **EXIT=8** with
   `FAIL! : UndoBoundsTest::anAbsentCoalescingTargetIsNotTheValueZero() … (plugin.param_set:ch-1:fx-2:0:0
   is BOTH the index-addressed and the name-addressed key)`. Restored (`git apply logs/fix.patch`,
   EXIT=0, rebuilt EXIT=0, `logs/test-10.log`): **EXIT=0**, 8/8 tests passed. The earlier cycle on the
   same product change gave the same pair (`logs/test-6.log` EXIT=8, `logs/test-8.log` EXIT=0).
2. **The test is deterministic.** No sleeps, no wall clock, no `QThread::msleep` (unlike the pre-existing
   window slot): both new slots call the pure function `control::coalescingKey` with argument objects
   built in the test, and compare strings. Every value is injected; the only seam is the function under
   test itself.
3. **The fix is at the cause and complete.** The cause is the conversion of an absent value in
   `coalescingKey` — fixed there, once. Both paths into the rule call that function
   (`ControlRegistry.cpp:553`, `ControlRegistryRecords.cpp:76`). Every other coalescing row's targets
   are required by its args schema, so only `plugin.param_set` could lose a field; the wrapper
   `rack.macro_set_pair` coalesces on the nested `rack.macro_set` arguments. The header's contract and
   the code now agree (`include/ControlUndoCoalescing.h:109-113`).
4. **No collateral damage.** The change touches only keys built from an ABSENT field: present strings
   and numbers are converted exactly as before, so every existing run still merges
   (`aNameAddressedRunKeepsOneKey`, and `aTwoHundredCallDragIsOneUndoStep` /
   `coalescingOffReproducesTheOldBehaviour` / `aPauseADifferentTargetAndAnotherCommandAllBreakTheRun`
   in the same file). Keys are in-memory only — they appear in no project file, journal, record or
   reply — so old projects and saved data load exactly as before, and no limit or check was added.
   The 8 coalescing/reversibility tests that exist in this build all pass (`logs/test-10.log`); the two
   socket transcripts pass too (`logs/test-8.log`). Undo stays one honest step per gesture: the rule
   only decides WHICH steps merge, and the merge itself is untouched.
5. **Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE** — no code reference is needed for those; the
   defect was reproduced on this branch (`logs/test-2.log`, `logs/test-9.log`).

Nothing new runs on the audio thread: `coalescingKey`/`coalesceOrOpenStep` are called from
`ControlRegistry::runHandler` (the agent/dispatch thread) or from the GUI's in-process invoke, never
from a process/render function, and the added branch allocates nothing.

## Other findings (not fixed here)

1. `QString::number(value.toDouble())` (same function, `ControlUndoCoalescing.cpp:124`) formats with
   Qt's default `'g'`/6 significant digits, so large integer targets alias: measured this session on
   Qt 6.12.0, `QString::number(1234567.0)` and `QString::number(1234568.0)` BOTH give `1.23457e+06`,
   so `chord.set` at those two ticks could merge into one undo step. Separate defect, separate test.
2. `docs/UNDO-BOUNDS.md:114` lists `rack.macro_set_pair`'s targets as `channel,x_macro,y_macro`, but the
   row declares `channel,macro` (`src/core/ControlReversibilityTableAction.cpp:340-347`) and the
   command's arguments are `channel,x_macro,x_value,y_macro,y_value`
   (`src/core/ControlCommandsRackMacroPair.cpp:206-216`). The wrapper's key actually comes from the
   nested `rack.macro_set` call, so the declared field can never be filled; behaviour is unchanged by
   this fix (the key stays constant per channel) but the declaration and the doc disagree.
3. In `logs/test-4.log` both socket transcripts failed at `plugin.load` with "the LADSPA host plugin
   'ladspaeffect' is not in this build" although the same binary state passes minutes later
   (`logs/test-7.log`, `logs/test-8.log`). That is a plugin-catalogue/environment flake worth its own
   investigation, not a coalescing defect.
