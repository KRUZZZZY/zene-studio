FIXED

new-p15-224 (port): the undo-history row no longer derives the journal step it names from a JSON
`double`. The transaction record publishes its 64-bit serial as exact decimal text in `step_text`
(`src/core/ControlTransactions.cpp:378`) beside the existing unchanged `step` number, and the panel
parses that text as an unsigned integer (`src/gui/UndoHistoryPanel.cpp:323`). A high-bit serial can
therefore be neither rounded above 2^53 nor converted out of range past `qlonglong`'s maximum.

## Port notes (round 3 diagnostic checkpoint)

The two unit commits `ed6a9f9dd5` (fix) and `85e7ca0570` (round-2 test) were ported onto this
branch's base `6eb5ab5b31` (`050/m0-train-83`, which contains `050/m0-train-82`):

- `tests/src/gui/UndoHistoryPanelTest.cpp`: the target's `QLabel`, `QRegularExpression` includes and
  its `labelTexts` helper and `theHelpNoteSpeaksOfTheButtonAndNotItsCommandId` test were retained;
  the unit's `QList` include, `recordCompletedStep` helper, `theRowKeepsAHighBitSerialExactly` and
  `aClickedRowJumpsToTheStepItNames` tests were added. Includes keep `QLabel`, `QList`,
  `QListWidget` and `QRegularExpression` together.
- `src/core/ControlTransactions.cpp`: `step_text` publication re-applied inside the target's current
  `transactions()`; the target's newer transaction-bounding code (`boundRecord`,
  `trimTransactions`, `recordTransaction`, `adoptDeferredStep`, `refused` reporting) is untouched.
- `src/gui/UndoHistoryPanel.cpp`: row data now `tx["step_text"].toString().toULongLong()`; the
  target's help note and all other GUI behaviour are unchanged.

## Verdict and evidence

REAL at the branch base: `src/gui/UndoHistoryPanel.cpp` read the record's step as
`static_cast<qlonglong>(tx.value("step").toDouble())`, and `transactions()` published
`static_cast<double>(tx.step)`. Past 2^53 the JSON double rounds the serial; past `qlonglong`'s
maximum the conversion is undefined.

Fix at the cause:
- `src/core/ControlTransactions.cpp:377-378` keeps `step` for existing readers and adds
  `step_text = QString::number(static_cast<qulonglong>(tx.step))`.
- `src/gui/UndoHistoryPanel.cpp:319-323` reads `step_text` as `toULongLong()`.

Callers/siblings checked: the jump command reads the C++ record's native `quint64` step
(`src/core/ControlCommandsHistoryJump.cpp`), `control.undo`'s eviction refusal reads the C++ struct,
and existing JSON readers of `step` are unchanged. No control command, schema, undo step, realtime
audio-thread code or saved project data changed (`bytes` still counts the same fields, and records
are in-memory only).

## Regression proof (RED/GREEN, including step 4b reverse-apply)

All commands were run in this worktree with logs under
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-224-port.r3/logs`.

| step | command | exit | log / result |
|---|---|---|---|
| RED build (tests added, product unfixed) | `cmake --build build --target zene UndoHistoryPanelTest -j4` | 0 | `build-1-red.log` |
| RED test | `cd build/tests && ctest -R '^UndoHistoryPanelTest$' --output-on-failure` | **8** | `test-1-red.log`: `FAIL! ... theRowKeepsAHighBitSerialExactly() 'older.toULongLong() == rounded' returned FALSE. (the row names step 9007199254740992, its record 9007199254740993)` at `UndoHistoryPanelTest.cpp(471)`; 13 passed, 1 failed |
| GREEN build | `cmake --build build --target zene UndoHistoryPanelTest -j4` | 0 | `build-2-green.log` |
| GREEN test | `cd build/tests && ctest -R '^UndoHistoryPanelTest$' --output-on-failure` | **0** | `test-2-green.log` |
| 4b patch | `git diff -- src/core/ControlTransactions.cpp src/gui/UndoHistoryPanel.cpp > .../logs/fix.patch` | 0 | `fix.patch` (36 lines) |
| 4b reverse apply | `git apply -R .../logs/fix.patch` | 0 | applied cleanly |
| 4b reversed build | `cmake --build build --target zene UndoHistoryPanelTest -j4` | 0 | `build-3-reversed.log` |
| 4b reversed test | `cd build/tests && ctest -R '^UndoHistoryPanelTest$' --output-on-failure` | **8** | `test-3-reversed.log` (1 failed / 1) |
| 4b reapply | `git apply .../logs/fix.patch` | 0 | applied cleanly |
| 4b restored build | `cmake --build build --target zene UndoHistoryPanelTest -j4` | 0 | `build-4-restored.log` |
| 4b restored test | `cd build/tests && ctest -R '^UndoHistoryPanelTest$' --output-on-failure` | **0** | `test-4-restored.log` |
| related family build | `cmake --build build --target zene UndoBoundsTest ControlRegistryNestingTest ControlRegistryObserverTest UndoHonestyStateTest CustomAccessTest -j4` | 0 | `build-5-family.log` |
| related family tests | `cd build/tests && ctest -R '^(UndoHistoryPanelTest\|UndoBoundsTest\|ControlRegistryNestingTest\|ControlRegistryObserverTest\|UndoHonestyStateTest\|CustomAccessTest)$' --output-on-failure` | **0** | `test-5-family.log`: 6/6 passed |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-224-port` | **0** | `gates-1.log`: every gate PASS, `RESULT: PASS` |

## GUI proof

The GUI-driver test is `UndoHistoryPanelTest::aClickedRowJumpsToTheStepItNames`
(`tests/src/gui/UndoHistoryPanelTest.cpp:488`). It builds a real journal state with two `track.add`
commands, checks the rows name `topStepSerial()`/`previousStepSerial()`, clicks the older row in the
viewport, clicks "Undo to Here", and asserts the track count, journal depth and summary. Driver
command: `cd build/tests && ctest -R '^UndoHistoryPanelTest$' --output-on-failure`, exit 0
(`test-4-restored.log`; GUI interactions and QINFO capture lines are recorded in `test-1-red.log`
from the same binary).

Captures were opened and inspected this session (generated by `capturePanel`, which calls the
product's `window.screenshot` when a window is active and falls back to the panel's own `grab()` on
the offscreen platform):

| file | sha256 | what it shows |
|---|---|---|
| `build/tests/new-p15-224-undo-history-selected.png` | `0fda543379fe732e5dfe89eb5bceb9af57350c5f038141fea337464fe1f310ab` | after the row click: "Add Track" row highlighted, `Undo to Here` enabled, summary "6 step(s) to undo, 0 to redo" |
| `build/tests/new-p15-224-undo-history-after-jump.png` | `4e5aeb1b9448ff1e951a9c8b6fb506f89275abce5a1dfe7df109c83efaaf5cbc` | after clicking `Undo to Here`: summary "4 step(s) to undo, 2 to redo", `Redo` enabled, `Undo to Here` disabled |
| `build/tests/new-p15-224-undo-history-rows.png` | `27b14bca73cf43dbd7f7671f7f22e2216603e2e178f371cfbc43a7021ff1d0b2` | the rows left by the completed-edit records (serial values are row data and asserted by the test) |

## Test matrix

| path | driven by | assertion |
|---|---|---|
| normal selection + jump | `aClickedRowJumpsToTheStepItNames`: real two-command journal state | rows carry the journal's serials; click selects; Undo to Here restores tracks and depth |
| precision failure | `theRowKeepsAHighBitSerialExactly`: injects 2^53+1 and 2^63+1 via `recordCompletedEdit` | rows name the exact serials (fails at base) |
| process record (step 0) | existing `aJumpOnAProcessRecordLeavesTheOlderProjectEditAlone` | step 0 remains 0, not treated as a journal step |
| existing GUI help note | target's `theHelpNoteSpeaksOfTheButtonAndNotItsCommandId` retained and passing | no command ids in labels |
| exhaustion / reconfiguration | existing `UndoBoundsTest`, `theLimitsRowSetsTheCapsAndTheMergeWindow`, `theSaveWithProjectBoxSetsTheProjectsChoice` | bounds/settings untouched; 6/6 related family pass |
| audio thread | fix is only in `ControlRegistry::transactions()` (control thread) and panel `refresh()` (GUI thread) | no allocation/lock/log added to audio thread |
| platforms | `QString::number(qulonglong)`, `QString::toULongLong`, `QVariant(quint64)`; test builds capture paths with `QDir::current()` | Qt 5.15 / Qt 6 and MSVC-safe |

## Self-check

* Every verdict is backed by a command/output in this session: RED exit 8 with the exact rounding
  assertion, GREEN exit 0, reverse-apply RED exit 8, restored GREEN exit 0, related family exit 0,
  gates exit 0.
* The regression test is deterministic: no sleeps, timers, wall-clock timing or races; serials are
  injected through `recordCompletedEdit` and journal serials are read from `ProjectJournal`.
* No test was skipped or weakened; existing target test `theHelpNoteSpeaksOfTheButtonAndNotItsCommandId`
  and its `labelTexts` helper were kept.
* No control commands, audio-thread work, schemas or registration lists were added or changed.

## Other findings

* `transactions()` still publishes `step` as a JSON double for compatibility; clients that need an
  exact 64-bit serial should read `step_text`.
* The panel rebuilds its list on `refresh()` and does not retain selection across the rebuild
  (existing behaviour, visible in the after-jump capture).
