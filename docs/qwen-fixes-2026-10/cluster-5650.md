ALREADY-FIXED

Cluster 5650 — `source_bytes` reports UTF-16 units rather than source bytes

## Verdict evidence

The defect is already fixed on this branch by commit `6bb874de58`
"Fix schedule source_bytes counting UTF-16 units (cluster new-p12-231-port)",
an ancestor of HEAD (`be86a89e2f`; `git merge-base --is-ancestor` EXIT=0).

All three producers now report UTF-8 bytes, matching the cap unit:

- `src/core/ControlCommandsLivecode.cpp:198` — `livecode.schedule` reply:
  `out.insert(QStringLiteral("source_bytes"), static_cast<qint64>(source.toUtf8().size()));`
- `src/core/ScriptClock.cpp:356` — `scheduleState()`:
  `out.insert(QStringLiteral("source_bytes"), entry.source.toUtf8().size());`
- `src/core/ScriptClock.cpp:524` — `stateJson()` schedules entry:
  `one.insert(QStringLiteral("source_bytes"), entry.source.toUtf8().size());`
- `src/core/ScriptClock.cpp:285-287` — cap already in bytes:
  `const int sourceBytes = source.toUtf8().size();` with comment
  "count the encoded size, not the UTF-16 units".

The prior port report is `docs/qwen-fixes-2026-10/cluster-new-p12-231-port.md`.

## Regression proof (RED / GREEN by reverting the fix)

The existing tests already encode the regression, so no product or test
change was needed. To prove they catch the bug, the three `.toUtf8().size()`
sites were temporarily reverted to `.size()` (patch saved as `fix.patch`),
rebuilt, and tested; then restored.

Commands (build from worktree root, ctest from `build/tests`):

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| Build (fixed tree) | `cmake --build build --target ScriptClockTest zene -j4` | 0 | `build-1.log` |
| Test fixed tree | `ctest -R 'ScriptClockTest\|ControlLivecodeCommands' --output-on-failure` | 0 | `test-1.log` |
| Revert to `.size()` | `git diff -- src/core/ScriptClock.cpp src/core/ControlCommandsLivecode.cpp > .../logs/fix.patch` (after temporary edit) | 0 | `fix.patch` |
| Build reverted | `cmake --build build --target ScriptClockTest zene -j4` | 0 | `build-2-red.log` |
| Test reverted (RED) | `ctest -R 'ScriptClockTest\|ControlLivecodeCommands' --output-on-failure` | 8 | `test-2-red.log` |
| Restore fix | `git apply -R .../logs/fix.patch` | 0 | — |
| Build restored | `cmake --build build --target ScriptClockTest zene -j4` | 0 | `build-3-green.log` |
| Test restored (GREEN) | `ctest -R 'ScriptClockTest\|ControlLivecodeCommands' --output-on-failure` | 0 | `test-3-green.log` |

RED output (`test-2-red.log`): `ScriptClockTest::scheduleStateReportsUtf8Bytes`
Actual 13, Expected 14 (`tests/src/core/ScriptClockTest.cpp:429`); 19 passed,
1 failed. `ControlLivecodeCommands`: `source_bytes=137 expected=138`;
`livecode.get_source`/`get_state` source_bytes 25 vs 26 expected — both
failures are the UTF-16-vs-UTF-8 off-by-one for `é`.

GREEN output (`test-3-green.log`): 2/2 passed (`ScriptClockTest`,
`ControlLivecodeCommands`).

Test coverage:
- `tests/src/core/ScriptClockTest.cpp:403-432` `scheduleStateReportsUtf8Bytes`
  schedules `-- ` + U+00E9 + `\nreturn 1` (13 UTF-16 units, 14 UTF-8 bytes,
  `expected != source.size()` asserted at line 412) and compares both
  `scheduleState` and `stateJson` `source_bytes` to `source.toUtf8().size()`.
- `tests/control-livecode-commands.py:253-262` asserts the `livecode.schedule`
  reply `source_bytes == len(source.encode('utf-8'))`; lines 429-442 cover
  `get_source`/`get_state`.

No timing/sleeps in the byte-count assertions (ControlLivecodeCommands uses
transport polling for fire checks, unrelated to the byte counts).

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
EXIT=0, RESULT: PASS (log `feature-check.log`). 0 changed product files.

## Self-check

- ALREADY-FIXED with proof: code at `ControlCommandsLivecode.cpp:198`,
  `ScriptClock.cpp:356`, `ScriptClock.cpp:524`, cap at `ScriptClock.cpp:287`;
  ancestor commit `6bb874de58` verified by `git merge-base --is-ancestor` EXIT=0.
  Yes.
- Regression test fails without the fix and passes with it: demonstrated by
  the revert proof above (RED EXIT=8, GREEN EXIT=0). Yes.
- Siblings checked: all three producers plus the cap use `toUtf8().size()`;
  GUI consumer (`LivecodePanel`) only displays the value. Yes.
- Collateral: no product change, so no behaviour change; `source_bytes` is
  transient reporting, not persisted. Yes.
- Realtime/undo/commands: control-thread JSON only; no new command; undo
  inverse unchanged. Yes.
- Registration/gates: no new files; feature_check PASS. Yes.

## Other findings

None.
