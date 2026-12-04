ALREADY-FIXED

# Cluster 2877 — `note.transform_where` accepts unbounded amounts

Finding (Luna patrol, BUG 10): `amount` has no range in the schema and the handler narrows it with
`toInt()`, so a value outside `int` becomes 0 (a silent no-op) and `INT_MAX` could overflow the
transpose / velocity-offset arithmetic.

## Verdict: ALREADY-FIXED on this branch (the overflow half is a FALSE-POSITIVE)

The defect that was real (silent narrowing to 0) was fixed by commit `4e288ecb5d`
("fix(note): transform_where silently narrowed an amount it could not hold"), an ancestor of this
branch's HEAD (`git merge-base --is-ancestor 4e288ecb5d HEAD` printed ANCESTOR). This session changed
no product code; the commit of this report adds only this file.

| Claim | Evidence |
|---|---|
| `toInt()` narrowing is gone: `transformWhere` reads `amount` through `readAmount()`, which refuses a non-number, a fractional value, and a value outside `int` with `InvalidArgs` | `src/core/ControlCommandsNoteShape.cpp:527-543` (helper), `:558-559` (call) |
| Validation runs before any note is touched (before `NoteTransform::select`, `checkpointNoteEdit` and `act`) | `src/core/ControlCommandsNoteShape.cpp:559` precedes `:560`, `:569`, `:570` |
| Overflow claim is false: `transposedKey` clamps the shift to ±`NumKeys` before the add, and the result to a key | `src/core/NoteTransform.cpp:94-101` (comment: "key + INT_MAX would overflow before the clamp saw it") |
| Same for velocity offset: delta is bounded first, so the sum cannot overflow | `src/core/NoteTransform.cpp:103-106` (`offsetVolume`), used by `offsetVelocity` at `:198-212` |
| Why the bound is in the handler, not the schema: the schema is `integerProperty()` (`src/core/ControlVocabulary.cpp:85`); changing the registered property would move the ControlCommandsSnapshot canary | commit message of `4e288ecb5d` |
| Regression test exists | `tests/src/core/NoteShapeValidationTest.cpp:292-308` (`aTransformAmountMustBeAWholeNumberTheHandlerCanHold`): 2147483648.0 and 2.5 are refused `InvalidArgs`, no note moves, a legal 12 still transposes |

"Action-specific bounds" (the finding's fix line): not added on purpose. Within `int`, a large
transpose or velocity offset is a defined operation (it clamps at the key / velocity limits), so a
tighter per-action limit would reject input that has meant "as far as it goes" until now (definition
of done 4). The silent no-op was the only unsafe behaviour.

## Proof the test catches the bug (red / green)

`git apply -R` of `4e288ecb5d`'s diff did not apply (the file moved on), so the red state was built
by hand: line 559 put back to `amount = args.value("amount").toInt();` and `readAmount` marked
`[[maybe_unused]]` (a first attempt without it failed to build, `-Werror=unused-function`,
`build-red-0-unused-function.log`, EXIT=2). That edit is saved as `revert-fix.patch` in the log folder,
and was reversed with `git apply -R` (EXIT=0) afterwards. Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/2877.r1/logs/`.

| Step | Command | EXIT |
|---|---|---|
| green, before reverting | `cmake --build build --target zene NoteShapeValidationTest` > build-green-1.log | 0 |
| | `cd build/tests && ctest -R '^NoteShapeValidationTest$' --output-on-failure` > test-green-1.log | 0 (1/1 passed) |
| RED build | `cmake --build build --target zene NoteShapeValidationTest NoteEditingCommandsTest NoteTransformTest` > build-red-1.log | 0 |
| RED test | `cd build/tests && ctest -R '^NoteShapeValidationTest$' --output-on-failure` > test-red-1.log | 8 (11 passed, 1 failed) |
| RED family | `ctest -R '^(NoteEditingCommandsTest\|NoteTransformTest)$'` > test-family-red-1.log | 0 |
| restore | `git apply -R revert-fix.patch` | 0 (`git status` clean) |
| GREEN build | `cmake --build build --target zene NoteShapeValidationTest NoteEditingCommandsTest NoteTransformTest` > build-green-3.log | 0 |
| GREEN test | `cd build/tests && ctest -R '^NoteShapeValidationTest$' --output-on-failure` > test-green-3.log | 0 (1/1 passed) |
| GREEN family | `ctest -R '^(NoteEditingCommandsTest\|NoteTransformTest)$'` > test-family-green-3.log | 0 (2/2 passed) |

RED failure, from test-red-1.log: `NoteShapeValidationTest::aTransformAmountMustBeAWholeNumberTheHandlerCanHold()`,
`tests/src/core/NoteShapeValidationTest.cpp:297`: `transform({}, "transpose", 2147483648.0)` returned
`0` (ControlErrorKind::None), expected `InvalidArgs` (3). The other 11 test functions passed.

Gates: `python3 -I /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` > feature-check-1.log:
EXIT=0, RESULT: PASS (8 PASS, 0 FAIL: fork-sources, all-sources-reproduce, no-upstream-regression,
check-namespace, no-tautology, doc-figures, complexity, file-length). It ran with 0 changed product files,
since this session adds a report only.

## Re-run in a second session (fresh logs, `-s2-`)

A later session re-verified the verdict and re-ran the proof with `revert-fix.patch` (the by-hand revert
described above). Logs are in the same folder; EXIT codes as seen.

| Step | Command | EXIT |
|---|---|---|
| RED apply | `git apply $L/revert-fix.patch` (only `src/core/ControlCommandsNoteShape.cpp` changed) | 0 |
| RED build | `cmake --build build --target zene NoteShapeValidationTest -j4` > build-s2-red.log | 0 |
| RED test | `cd build/tests && ctest -R '^NoteShapeValidationTest$' --output-on-failure` > test-s2-red.log | 8 (`NoteShapeValidationTest.cpp(297)`: transform({}, "transpose", 2147483648.0) returned 0, expected InvalidArgs 3) |
| restore | `git apply -R $L/revert-fix.patch`; `git status --short` empty | 0 |
| GREEN build | `cmake --build build --target zene NoteShapeValidationTest NoteEditingCommandsTest NoteTransformTest -j4` > build-s2-green.log | 0 |
| GREEN test | `ctest -R '^NoteShapeValidationTest$'` > test-s2-green.log | 0 (1/1 passed) |
| GREEN family | `ctest -R '^(NoteEditingCommandsTest\|NoteTransformTest)$'` > test-s2-family.log | 0 (2/2 passed) |
| gates | `python3 -I .../feature_check.py <worktree>` > feature-check-2.log | 0, RESULT: PASS (8 PASS) |

I re-read `readAmount` (`src/core/ControlCommandsNoteShape.cpp:527-543`, called at `:559`) and
`transposedKey` / `offsetVolume` (`src/core/NoteTransform.cpp:98-110`) in this session; they match the table above.

## Self-check

`submit_check.py` (submit-check-1.log, EXIT=0) printed `RESULT: PASS` with five ASK items, answered here.

- Red/green: with the fix reverted the test fails (ctest EXIT=8, `NoteShapeValidationTest.cpp:297`); with it, EXIT=0 (table above).
- Deterministic: the test calls the handler through the registry with fixed values (2147483648.0, 2.5, 12) and checks note keys and velocities. There are no timers, sleeps, threads or clocks.
- Cause and siblings: the cause is the `toInt()` narrowing at the only reader of `transform_where`'s `amount`. Every other `"amount"` in `src/core/` (ControlCommandsDeviceParams.cpp, ControlCommandsMixerRoutes.cpp, ...) is a `double` for a different command and has no `toInt()`. `note.select_where` shares `filterFrom` but takes no `amount`. The other transform commands (`note.transpose`, `note.velocity_offset`) are separate handlers that this finding does not name; I did not audit them.
- Collateral damage: only a non-number, a fraction, or a value outside int is newly refused. Every in-range whole amount behaves as before, and the clamps in `NoteTransform.cpp:98-106` still apply. Nothing is saved or loaded by this path.
- ALREADY-FIXED evidence: the code citations in the first table, plus `4e288ecb5d` being an ancestor of HEAD.
- Realtime: nothing changed; `transformWhere` is a control-thread handler, not audio-thread code.
- Undo: unchanged; validation happens before `checkpointNoteEdit`, so a refused amount takes no undo step
  (the test asserts no note moved).
- New command: none added; the ControlCommandsSnapshot canary is untouched.

Delegation: Haiku ran the green and red builds and ctest runs and the gates (3 task runs; its first red
attempt hit a patch that no longer applies, so I made the red edit myself and had it rebuild and run). In the
second session Haiku ran the whole RED/restore/GREEN cycle once; I checked the logs and `git status` myself.

## Other findings

None.
