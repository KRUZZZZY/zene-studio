FIXED

# cluster new-p17-4 — `groove.apply` omits its jitter settings from the reply

## Verdict: REAL, fixed at the cause

The finding is real on this branch. `groove.apply`'s published `resultSchema` declares
`random_ticks`, `random_velocity` and `seed`
(`src/core/ControlCommandsGrooveEdit.cpp:418-420`), `readGrooveRandom` reads all three
(`:176-209`) and the recorded transaction target already carries them (`:260-262`), but the
`result` object the handler answers with (`:264-275`) inserted only `clip`, `track`, `name`,
`strength`, `note_count`, the move counts and `__transaction`. The three keys were declared
and never answered, so a successful jittered apply said nothing about the jitter it used.

The sibling is the contract: `groove.quantize` reports its own jitter —
`humanise_ticks`, `humanise_velocity`, `seed` — at `:378-380`, from the same
`NoteTransform::QuantizeOptions` it applied. `groove.apply` was the one verb of the pair
whose reply did not echo its settings.

### Fix (product code)

`src/core/ControlCommandsGrooveEdit.cpp:272-274` — the handler now inserts the three values
it passed to `applyGroove` (`:251`) into the result:

```cpp
	result.insert(QStringLiteral("random_ticks"), static_cast<int>(randomTicks));
	result.insert(QStringLiteral("random_velocity"), randomVelocity);
	result.insert(QStringLiteral("seed"), static_cast<int>(seed));
```

No schema change (the keys were already declared), no new command, no change to the
arithmetic, the undo step (one MidiClip journal checkpoint, taken before the edit at
`:250`), the transaction target, or the save format.

## Regression test

`tests/src/core/ControlGrooveCommandsTest.cpp:213` — `applyReportsTheJitterItUsed`, in the
existing test file for the group. It asserts three things:

1. a `groove.apply` made with `random_ticks: 6`, `random_velocity: 20`, `seed: 12345`
   reports exactly those values (each read with `toInt(-1)`, so a missing key fails as -1
   and cannot pass as the zero it would otherwise default to);
2. the jitter actually did something (the jittered take differs from the same notes'
   plain landing), and an apply that asks for no jitter reports `0 / 0 / 0` rather than
   leaving the keys out;
3. the report is SUFFICIENT: an apply driven by nothing but the numbers read back out of
   the reply — a fresh clip with the same four notes — lands on the same take.

The draw is a pure function of the seed and each note's own identity (key, position,
length — `src/core/GrooveTemplate.cpp:426-437` and `:441-449`), so the third assertion is deterministic:
no wall clock, no sleep, no race.

## Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-4.r1/logs`)

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-4`
(branch `bugs/qwen-new-p17-4`); test runs are from `build/tests`.

| # | command | log | EXIT |
|---|---|---|---|
| 1 | `cmake --build build --target ControlGrooveCommandsTest -j4` | build-1.log | 0 |
| 2 | `./ControlGrooveCommandsTest applyReportsTheJitterItUsed` (test only, no fix yet) | test-1-red-single.log | 1 |
| 3 | `cmake --build build --target zene ControlGrooveCommandsTest -j4` (with the fix) | build-2.log | 0 |
| 4 | `./ControlGrooveCommandsTest applyReportsTheJitterItUsed` | test-2-green-single.log | 0 |
| 5 | `cmake --build build --target GrooveTemplateTest -j4` | build-3.log | 0 |
| 6 | `ctest -R '^(GrooveTemplateTest\|ControlGrooveCommandsTest\|ControlGrooveCommands)$' --output-on-failure` | test-3-green-family.log | 0 |

Run 2's failure is the finding exactly:

```
FAIL!  : ControlGrooveCommandsTest::applyReportsTheJitterItUsed() Compared values are not the same
   Actual   (jittered.result.value(QStringLiteral("random_ticks")).toInt(-1)): -1
   Expected (6)                                                              : 6
   Loc: [../../tests/src/core/ControlGrooveCommandsTest.cpp(242)]
```

### 4b — the test catches the bug

| # | command | log | EXIT |
|---|---|---|---|
| 7 | `git diff -- src/core/ControlCommandsGrooveEdit.cpp > .../logs/fix.patch` | fix.patch (17 lines) | 0 |
| 8 | `git apply -R .../logs/fix.patch` | git status: only the test modified | 0 |
| 9 | `cmake --build build --target ControlGrooveCommandsTest -j4` | build-4-sans-fix.log | 0 |
| 10 | `./ControlGrooveCommandsTest applyReportsTheJitterItUsed` | test-4-red-proof.log | 1 |
| 11 | `git apply .../logs/fix.patch` | git status: both files modified | 0 |
| 12 | `cmake --build build --target zene ControlGrooveCommandsTest -j4` | build-5-restored.log | 0 |
| 13 | `./ControlGrooveCommandsTest applyReportsTheJitterItUsed` | test-5-green-proof.log | 0 |

Run 10 prints the same `Actual: -1 / Expected: 6` failure as run 2; run 13 prints
`PASS : ControlGrooveCommandsTest::applyReportsTheJitterItUsed()` with
`Totals: 3 passed, 0 failed, 0 skipped`.

### Gates

`FEATURE_CHECK_LOG_DIR=.../logs/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
— gates-1.log, EXIT=0:

```
feature-check kads-new-p17-4 (base 8e48d6bd3, 2 changed files; logs in .../logs/feature-check)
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

## Test matrix

| path | what is held | result |
|---|---|---|
| normal | jittered apply reports `random_ticks`/`random_velocity`/`seed` equal to the arguments, and the jitter moved the take | `applyReportsTheJitterItUsed` PASS |
| reconfiguration / default | an apply with no jitter arguments reports `0 / 0 / 0` (the values it used), not missing keys | same test PASS |
| sufficiency | a second clip's apply driven only by the reply's numbers reproduces the first take | same test PASS |
| failure | refusals still change nothing: a missing groove name `NotFound`, a clip with no notes `Refused`, `strength` outside 0..1 `InvalidArgs` | `refusalsAreTypedAndChangeNothing` in the same file, PASS in run 6 |
| argument bounds | `random_ticks` 0..192, `random_velocity` 0..200 and `seed` 0..2147483647 are enforced by the declared `argsSchema` before the handler (`ControlRegistry.cpp:255`) and again by `readGrooveRandom` (`:176-209`); this change touches neither, and the new test asserts the in-range values, not a new limit | unchanged |
| exhaustion | no unbounded resource: the reply carries three declared integers; sizes are still bounded by the schema (0..192, 0..200, 0..2147483647) and by `note_count` | n/a — nothing allocated or grown |
| audio thread | the handler is a control-thread command (`ControlRegistry::invoke`); the added lines are three `QJsonObject::insert` in that handler, never on the audio path | verified by reading the call path; no realtime code touched |
| platforms | only `QJsonObject::insert`, `QJsonValue::toInt(int)`, `QString::arg` — Qt 5 and Qt 6 API, no Qt-6-only call added | portability unchanged |

## Self-check

Answers to the submission check's ASK items.

1. **The regression test fails with the product change reverted and passes with it.**
   Reverted (run 10): `./ControlGrooveCommandsTest applyReportsTheJitterItUsed` →
   `Actual: -1, Expected: 6`, EXIT=1 (test-4-red-proof.log). Restored (run 13): PASS,
   EXIT=0 (test-5-green-proof.log). The earlier run 2 (before the fix existed) shows the
   same failure, EXIT=1 (test-1-red-single.log).
2. **The test is deterministic.** No wall clock, no sleeps, no threads: it injects the
   jitter values and the seed (`6 / 20 / 12345`) into the command, and the arithmetic is a
   pure function of the seed and each note's key, position and length
   (`src/core/GrooveTemplate.cpp:426-437` and `:441-449`). The reproducibility assertion compares two
   clips built by the same fixture, not two moments in time.
3. **The fix is at the cause and complete.** The cause is the missing inserts in
   `grooveApply`'s `result` (`:264`); the fix adds exactly the three values the schema
   declares and the transaction target already carries (`:260-262`). Siblings of the
   changed command, checked and unchanged:
   - `groove.quantize` — already reports its jitter (`humanise_ticks`, `humanise_velocity`,
     `seed`, `:378-380`); consistent, no edit needed.
   - `groove.list` / `groove.extract` — read and pool-capture verbs, no jitter arguments;
     `groove.extract` reports `notes_read`/`replaced`/`clip`/`track`, all inserted.
   - `groove.set` / `groove.remove` / `groove.rename` (`ControlCommandsGroovePool.cpp`) —
     results built by `groovePoolResult` plus their own `groove`/`replaced`/`removed`/
     `renamed`/`renamed_to` keys, all inserted; untouched.
   `grooveApply` has one caller only — the handler registration at `:427` — so there is no
   second path into the function.
4. **No collateral damage.** No limit or check was added; the reply only gains three keys
   its own `resultSchema` already declares, so nothing that loads or saves a project
   changes (the save journal, the MidiClip checkpoint and the `__transaction` payload are
   untouched). The whole-tree checks in `feature_check.py` pass (run in gates-1.log), and
   the socket driver `ControlGrooveCommands`, which drives `groove.apply` over a real
   socket with `ZENE_CONTROL_CHECK_RESULTS` available, passes (run 6, 3/3).
5. **Verdict is FIXED, not ALREADY-FIXED / FALSE-POSITIVE**, so no code citation is owed
   for a claim; the evidence that the bug was real is run 2/run 10 above (the reply had no
   `random_ticks`, `random_velocity` or `seed`).
6. **Sibling commands in the changed command file** — `src/core/ControlCommandsGrooveEdit.cpp`
   registers `groove.apply` and `groove.quantize`; the group's other ids live in
   `ControlCommandsGroove.cpp` and `ControlCommandsGroovePool.cpp`. Each, in the order the
   check lists them:
   - `groove.apply` — the verb fixed here: its reply now carries the three jitter keys.
   - `groove.extract` — no jitter argument; reports `clip`, `track`, `notes_read`,
     `replaced`, `groove` and the pool state, all inserted. Unaffected.
   - `groove.list` — read-only; reports the pool state and, with `name`, `groove`. Unaffected.
   - `groove.quantize` — its own seeded jitter was already reported (`humanise_ticks`,
     `humanise_velocity`, `seed`, `:378-380`); this is the contract `groove.apply` now
     matches. No edit needed.
   - `groove.remove` — reports `removed`, `groove`, pool state; no jitter argument. Unaffected.
   - `groove.rename` — reports `renamed`, `renamed_to`, `groove`, pool state. Unaffected.
   - `groove.set` — reports `replaced`, `groove`, pool state. Unaffected.
   None of them shares `grooveApply` (`groove.apply`'s handler is the only caller, `:427`), so
   none can observe the change beyond the reply's three new keys.

## Other findings

- `tests/control-groove-commands.py` (`check_apply_random`, ~line 230) drives the jitter
  over the socket but never asserts that the reply echoes the amount and the seed. The C++
  test now holds that; adding it to the socket driver would be extra coverage, not
  required by this finding, and was left alone.
- The first family `ctest` run in this session (test-2-green-family.log) exited 8 because
  `GrooveTemplateTest` had not been built yet ("Not Run"). After building it (run 5), the
  family run passed 3/3 (run 6, test-3-green-family.log).
