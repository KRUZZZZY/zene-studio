FALSE-POSITIVE

Cluster new-p22-21: "groove.set ignores a non-array steps value" (`src/core/ControlCommandsGroovePool.cpp`, historical line 142 - the `.toArray()` line is line 145 today).

## Claim

The finding says that `readGrooveBody` converts `args.value("steps")` with `toArray()`, so "a string/number/object becomes an empty array and malformed input is accepted as 'no steps'", reachable as "groove.set with steps:'foo' succeeds instead of being refused".

That premise does not hold on this branch. `steps` is a **typed** argument of the command: `groove.set`'s args schema declares it through `grooveStepsProperty()`, which is `{"type": "array", "items": {"type": "object"}}`, and `ControlRegistry::dispatch` validates the arguments against that schema **before** the handler runs. A `steps` that is a string, a number, a boolean, an object or null is refused with `ControlErrorKind::InvalidArgs` ("`args.steps: expected array`") and nothing is written, so the handler's `.toArray()` only ever sees an array. The finding's suggested fix ("check that steps is an array before converting, or make the schema's steps field strictly typed") is already the shipped behaviour of the second branch.

## Evidence

### (a) `steps` is declared as an array in `groove.set`'s args schema

- `src/core/ControlCommandsGroovePool.cpp:332`: the args schema of `groove.set` maps `steps` to `grooveStepsProperty()` (inside `registerGrooveSet`, `src/core/ControlCommandsGroovePool.cpp:325-333`).
- `src/core/ControlGrooveSupport.cpp:200-204`:
  ```cpp
  QJsonObject grooveStepsProperty()
  {
  	return QJsonObject{{QStringLiteral("type"), QStringLiteral("array")},
  		{QStringLiteral("items"), QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}}}};
  }
  ```
  Declared in `include/ControlGrooveSupport.h:121`.

### (b) The registry validates before the handler, and a non-array is a typed refusal

- `src/core/ControlRegistry.cpp:255-258`: `const QString invalid = validateArgs(cmd->argsSchema, args);` / `if (!invalid.isEmpty()) { return ControlResult::failure(ControlErrorKind::InvalidArgs, invalid); }` - this runs before the handler is called (`runHandler`, `ControlRegistry.cpp:287`; the handler is copied at `:271`).
- `src/core/ControlSchema.cpp:178-186` (`ControlRegistry::validateArgs`) validates the whole args object through `validateValue` (`:168-176`), whose first check is `checkType` (`ControlSchema.cpp:170`).

### (c) The code that refuses it, and the message it produces

- `src/core/ControlSchema.cpp:56`: `if (type == QLatin1String("array")) { return value.isArray(); }` inside `typeMatches`.
- `src/core/ControlSchema.cpp:66-82` (`checkType`) returns `"%1: expected %2"` for a value whose type does not match; `checkProperties` (`:130-148`) reaches it for the `steps` key because it is a declared property of the args object.
- So `{"steps": "foo"}` (and `5`, `{}`, `true`, `null`) produce `args.steps: expected array`, `ControlErrorKind::InvalidArgs`. The handler is never entered, so no groove is created.

### (d) No path into `grooveSet` bypasses that validation

- Wire: `src/core/ControlServer.cpp:565` `const ControlResult result = m_registry->invoke(cmdValue.toString(), args);` → `ControlRegistry::invoke` (`src/core/ControlRegistry.cpp:238`) → `dispatch` → `validateArgs`.
- In processes/tests: the area's own helper is the same call (`tests/src/core/GrooveTestSupport.h:68-72`: `lmms::ControlRegistry::instance()->invoke(id, args)`, documented "Invoke a command through the registry, exactly as the socket does").
- Undo: a pool edit's recorded inverse is a captured-journal checkpoint (`applies: "journal"`, `src/core/ControlGrooveSupport.cpp:98`, built by `groovePoolInverse`, `:86-110`); where an inverse **is** a command, `undoByCommand` dispatches it through `registry.invoke` (`src/core/ControlCommandsControl.cpp:383-392`), so the same validation applies. The recorded `groove.set` args are built by `grooveWriteArgs`, which emits an array (`src/core/ControlGrooveSupport.cpp:139-157`, the array at `:145-155`).
- Macros: a stored macro step is re-validated with `ControlRegistry::validateArgs` before it runs (`src/gui/ControlCommandsMacros.cpp:117`).
- `readGrooveBody` (`src/core/ControlCommandsGroovePool.cpp:117-146`) and `grooveSet` (`:169-208`) have exactly one caller each (`:179` and `:339`), both the registered command.

### (e) Reproduced on this build: the refusal happens, on the unmodified branch

I added a temporary slot to the area's existing test file, `tests/src/core/ControlGrooveCommandsTest.cpp`:

```cpp
	/*! A `steps` that is not an array is the client's error and is refused as
	 *  one. groove.set declares `steps` through grooveStepsProperty(), which is
	 *  {"type": "array", "items": {"type": "object"}}, and the registry validates
	 *  the arguments BEFORE the handler runs - so a string, a number, an object,
	 *  a boolean or null never reaches the handler's toArray() to be read as
	 *  "no steps". */
	void nonArrayStepsAreRefused()
	{
		const int groovesBefore = projectPool().size();
		const QVector<QJsonValue> malformed{QJsonValue(QStringLiteral("foo")), QJsonValue(5),
			QJsonValue(QJsonObject{{QStringLiteral("slot"), 0}}), QJsonValue(true),
			QJsonValue(QJsonValue::Null)};
		for (const QJsonValue& steps : malformed)
		{
			const ControlResult result = run(QStringLiteral("groove.set"),
				{{QStringLiteral("name"), QStringLiteral("typeless")},
					{QStringLiteral("length_ticks"), 12}, {QStringLiteral("step_ticks"), 12},
					{QStringLiteral("steps"), steps}});
			QVERIFY2(!result.ok, "a non-array 'steps' was accepted as no steps");
			QCOMPARE(result.errorKind, ControlErrorKind::InvalidArgs);
			// The refusal is the schema's own type check, not a later accident.
			QVERIFY2(result.errorMessage.contains(QStringLiteral("steps"))
					&& result.errorMessage.contains(QStringLiteral("expected array")),
				qPrintable(result.errorMessage));
			QVERIFY2(projectPool().find(QStringLiteral("typeless")) == nullptr,
				"a non-array 'steps' wrote a groove");
		}
		QCOMPARE(projectPool().size(), groovesBefore);
	}
```

It **passes on the unmodified tree** - which is the finding's refutation, not a regression test:

- `build-2.log` EXIT 0, `test-2.log` EXIT 0 (`1/1 Test #126: ControlGrooveCommandsTest ... Passed 0.81 sec`).
- Single-function run, `test-3.log` EXIT 0:
  ```
  PASS   : ControlGrooveCommandsTest::initTestCase()
  PASS   : ControlGrooveCommandsTest::nonArrayStepsAreRefused()
  PASS   : ControlGrooveCommandsTest::cleanupTestCase()
  Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 534ms
  ```
  The assertions per value are the ones above: refused, `InvalidArgs`, message contains "steps" and "expected array", and no groove written.

The temporary slot was then reverted (`git checkout -- tests/src/core/ControlGrooveCommandsTest.cpp`), and `ControlGrooveCommandsTest` was rebuilt and re-run from the reverted source so the build tree matches the branch (`build-3.log` EXIT 0, `test-5.log` EXIT 0).

### (f) Siblings: no other command takes a `steps` argument

`grooveStepsProperty()` is used in exactly two places: `groove.set`'s args schema (`src/core/ControlCommandsGroovePool.cpp:332`) and the groove read-back result schema `grooveDetailSchema()` (`src/core/ControlGrooveSupport.cpp:216`). `groove.list` takes `{name}` (`src/core/ControlCommandsGroove.cpp:237`), `groove.extract` takes `{clip, name, grid, length}` (`:256-262`), `groove.remove` takes `{name}` (`src/core/ControlCommandsGroovePool.cpp:354-355`), `groove.rename` takes `{name, to}` (`:376-379`), `groove.apply` / `groove.quantize` take no `steps`. So `groove.set` is the only command with a caller-supplied step list, and it is the one that already declares it strictly.

### (g) Precedent: the same mechanism is already pinned elsewhere

`tests/src/core/SessionCommandArgsTest.cpp:204-224` (`aNonArrayActionsValueIsRefused`) pins exactly this rule for another array-typed argument: "the registry validates the arguments against the command's schema before dispatch (`ControlRegistry::invoke` -> `validateArgs`) and `session.follow_set` declares `actions` as an array property, so a non-array is a typed refusal" - and it passes on this branch.

## Not changed

No product code was changed. An `isArray()` guard inside `readGrooveBody` would be **unreachable dead code** - the argument can only reach it after the type check in (c) - and the finding's second option ("make the schema's steps field strictly typed") is what the branch already does in (a). So procedure steps 4/4b (write a failing test first, then prove it catches the regression by reverting the product change) do not apply: with no product change there is no RED run to produce, and the reproduction in (e) passes on the unmodified tree by design. Nothing was weakened: no test, gate or ratchet was touched, and the report is the branch's only change.

## Commands and results

All commands ran in this worktree (`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-21`, branch `bugs/qwen-new-p22-21`, HEAD `e7d694fc07` before the report commit). Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-21.r1/logs`.

| Command | Log | EXIT |
| --- | --- | --- |
| `cmake --build build --target ControlGrooveCommandsTest -j4 > <logs>/build-1.log 2>&1` (tree with the temporary slot) | `build-1.log` | 0 - `[100%] Built target ControlGrooveCommandsTest` |
| `cd build/tests && ctest -R '^ControlGrooveCommandsTest$' --output-on-failure > <logs>/test-1.log 2>&1` | `test-1.log` | 0 - `1/1 Test #126: ControlGrooveCommandsTest ... Passed 0.72 sec` |
| `cmake --build build --target ControlGrooveCommandsTest -j4` (after adding the message assertion) | `build-2.log` | 0 - `[100%] Built target ControlGrooveCommandsTest` |
| `cd build/tests && ctest -R '^ControlGrooveCommandsTest$' --output-on-failure` | `test-2.log` | 0 - `Passed 0.81 sec`, `100% tests passed out of 1` |
| `cd build/tests && ./ControlGrooveCommandsTest nonArrayStepsAreRefused` | `test-3.log` | 0 - `PASS : ControlGrooveCommandsTest::nonArrayStepsAreRefused()`, `Totals: 3 passed, 0 failed` |
| `cd build/tests && ctest -R '^ControlGrooveCommands$' --output-on-failure` (the area's registered end-to-end socket test, on the reverted tree) | `test-4-groove-socket.log` | 0 - `1/1 Test #1000: ControlGrooveCommands ... Passed 2.98 sec`, `100% tests passed out of 1` |
| `cmake --build build --target ControlGrooveCommandsTest -j4` (reverted tree) | `build-3.log` | 0 - `[100%] Built target ControlGrooveCommandsTest` |
| `cd build/tests && ctest -R '^ControlGrooveCommandsTest$' --output-on-failure` (reverted tree) | `test-5.log` | 0 - `Passed 0.78 sec` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | 0 - `RESULT: PASS`; all eight rows PASS (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity` "no new item in your files", `file-length` "no new item in your files"); `GATES_EXIT=0` |

## Self-check

Answers to `submit_check.py`'s ASK list for this unit:

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** - Not applicable: the verdict is FALSE-POSITIVE and no product file changed, so there is no product change to revert and nothing to regress. The reproduction slot in (e) passes on the unmodified tree - `test-2.log` EXIT 0 and the single-function run `test-3.log` EXIT 0 - which is the evidence **for** the verdict. The claim is closed by the code references in (a)-(d).
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** - The reproduction drives the registry synchronously with five fixed JSON values (`"foo"`, `5`, `{slot:0}`, `true`, `null`) and fixed ids; no clock, no sleep, no thread, no retry. The reverted suite (`test-5.log`) and the socket test (`test-4-groove-socket.log`) are the area's existing registered tests, unmodified.
3. **"The fix is at the cause and complete: every caller and sibling checked and stays consistent."** - No fix was made. I did check every path into the handler: the single caller of `readGrooveBody` (`src/core/ControlCommandsGroovePool.cpp:179`), the single caller of `grooveSet` (`:339`), the wire path (`src/core/ControlServer.cpp:565`), the undo path (`src/core/ControlCommandsControl.cpp:383-392`, pool inverses are journal checkpoints, `src/core/ControlGrooveSupport.cpp:98`), the macro path (`src/gui/ControlCommandsMacros.cpp:117`), and the sibling commands with no `steps` argument (f). All are consistent with "the handler only ever sees a validated array".
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it."** - No product file changed, so no project load, save, undo step or command surface can change. `feature_check.py` ran on the unchanged sources with `RESULT: PASS` (`gates-1.log`, EXIT 0), including `no-upstream-regression`, and the area's end-to-end socket test `ControlGrooveCommands` passed (`test-4-groove-socket.log`, EXIT 0).
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it."** - Given in (a)-(d): `src/core/ControlCommandsGroovePool.cpp:332` (the args schema declares `steps` through `grooveStepsProperty()`), `src/core/ControlGrooveSupport.cpp:200-204` (`{"type": "array", "items": {"type": "object"}}`), `src/core/ControlRegistry.cpp:255-258` (`validateArgs` before the handler, `InvalidArgs` on failure), `src/core/ControlSchema.cpp:56` and `:66-82` (`type: "array"` requires `isArray()`, message `args.steps: expected array`), `src/core/ControlServer.cpp:565` (the socket goes through `invoke`), plus the reproduction in (e).

## Other findings

- The finding's line number drifted: historical line 142 is today's line 145 (`return readStepList(args.value(QStringLiteral("steps")).toArray(), out, error);`). Worth correcting in the patrol data so the next reader does not look at a blank line.
- `readStepList` (`src/core/ControlCommandsGroovePool.cpp:73-101`) still reads `slot`/`timing`/`velocity` through `toDouble(fallback)` after the array/object item check, so a *non-numeric* member of an otherwise well-typed step object (e.g. `{"slot": "0", "timing": 0}`) is read as the fallback and then refused by `GrooveTemplate::setStep` as out of range (`:90-98`) - typed, nothing written, but for a different reason than "not a number". That is a message-quality question outside this finding; not changed here.
- No TSan run: local TSan does not run on this box, so nothing in this report rests on a race measurement. The paths examined here are all synchronous control-thread code.
