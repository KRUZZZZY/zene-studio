FIXED

# Cluster 5171: positive scientific notation in modulation formulas

## What the finding says, and what this branch actually does

The finding reports that `number()`'s `m_pos += 2` in `src/core/ModulationFormula.cpp:191-195`
skips `e` and the first exponent digit, so `1e3` fails to compile and `1e30` reads as `1e0`.

The first half is **not** what the code does, and the two named examples do not reproduce. The
scanner is wrong in a narrower and different way: it accepts an exponent sign only when that sign is
`-`, so the positive scientific notation written with an explicit plus (`1e+3`) is refused. I
measured both claims before touching anything, with a scratch harness that links the real
`src/core/ModulationFormula.cpp` (`probe-5171.cpp`, run against the unmodified file):

```
1e3          ok=1 count=1 value=1 why=            <- compiles; 1000, clamped to 1
1e30         ok=1 count=1 value=1 why=            <- compiles; 1e30, not 1e0
1e-3         ok=1 count=1 value=0.001000000047 why=
1e+3         ok=0 count=0 value=0 why=unexpected 'e' at character 2   <- refused
1E+3         ok=0 count=0 value=0 why=unexpected 'E' at character 2   <- refused
1e+30        ok=0 count=0 value=0 why=unexpected 'e' at character 2   <- refused
1e           ok=0 count=0 value=0 why=unexpected 'e' at character 2   <- still refused after the fix
1e100        ok=0 count=0 value=0 why=a number too large to hold at character 6  <- cluster 3265's refusal, unchanged
```

Why `m_pos += 2` is not the defect the finding describes: the substring handed to `QString::toDouble`
is `m_text.mid(start, m_pos - start)` (`src/core/ModulationFormula.cpp:201`), taken from the first
digit of the mantissa, not from a cursor after the marker. Both characters the `+= 2` steps over are
inside that slice, so no exponent digit is lost — including when the exponent has several digits,
because the digit loop then runs to the end of the exponent. The existing guard test for exactly that
claim, `ModulatorToolsTest::positiveExponentsAreReadWhole`
(`tests/src/core/ModulatorToolsTest.cpp:138`, added by cluster 3265's commit `ec3bcae8bf`), passes on
this branch **before** and after my change (logs `test-02-red.log`, `test-12-slots.log`).

So the reported mechanism and its examples are false for this branch, while the exponent-sign handling
in the same function — the "optional sign" the finding's own remedy names — was genuinely incomplete:
`+` was never accepted, although `QString::toDouble` accepts `"1e+3"` and the language contract in
`include/ModulationFormula.h:38-49` documents plain "numbers" with no sign restriction. I fixed that
defect at the cause and left the reported-but-absent behaviour alone.

## The fix (product file: `src/core/ModulationFormula.cpp`)

- `exponentAhead()` (`:180-188`): the marker, an **optional sign** (`-` or `+`), then at least one
  digit. Before, the sign case recognized `-` only; `1e+3` therefore never entered the exponent branch
  and parsing died at the `e`.
- `number()` (`:190-207`): the exponent is now advanced one piece at a time — marker, optional sign,
  then every digit — exactly the remedy the finding prescribes, replacing `m_pos += 2`. The consumed
  range and the `mid(start, m_pos - start)` slice are unchanged for every input that already parsed.

Behaviour that stays identical, measured with the same probe after the fix (`probe-14-after.log`):
`1e3`, `1e30`, `1.5e2`, `2E4`, `5e0`, `1e-1`, `1e-2 * 100`, `1e-3`, `1e3 + 2`, `3.4e38` all parse to
the same values as before; `1e`, `1e+`, `1e++3`, `1e+ 3` are still refused, and `1e100` is still
refused as too large to hold (cluster 3265). A second probe run (`probe-24-edge-after.log`) covers the
edges: `1e+100` is refused as too large (`character 7`), `1e+39` too (`character 6`), `1E+38`,
`1e+0`, `0.5e+1`, `1.e+3` and `.5e+1` compile, `1e-100` compiles to 0, and the constant `e` in front of
a plus is untouched — `e+3` still parses as Euler + 3 (three ops), while `2 e+3` is still refused.

Callers and siblings checked: `compileFormula` has three call sites —
`src/core/ControlCommandsModulatorTools.cpp:135` (`modulator.formula_set`, which refuses a bad formula
before writing), `src/core/ModulationLayer.cpp:238` (a project load compiles the saved text and treats
a failure as an empty program) and the tests. `exponentAhead()` is called from `number()` only, and
`digitAt()` is shared with the mantissa loop and unchanged. No header changed, so no header consumer
needed a rebuild; `zene` and every family target were rebuilt anyway.

Registration: no file was added. `src/core/ModulationFormula.cpp` is `tests/fork-sources.txt:2179`,
`tests/src/core/ModulatorToolsTest.cpp` is `tests/fork-sources.txt:2957`; both lists already cover the
change (`fork-sources` gate PASS).

Realtime: the changed code is the control-thread compiler. `evaluateFormula` (`:267`), the only part
that runs on the audio thread, is untouched; nothing added allocates, frees, locks, waits or logs.
No command was added or changed, so the control-command snapshot and undo behaviour are untouched.

## The regression test

`tests/src/core/ModulatorToolsTest.cpp:161` — new slot `aSignedExponentIsReadWhole`:

- normal path: `1e+3`, `1E+3`, `2E+4`, `1.5e+2`, `1e+30` compile; `1e+2 * 0.01` is 1 (an in-range
  value, so the clamp cannot hide a wrong reading); `1e+23 / 1e+23` is exactly 1, which needs every
  exponent digit to belong to the number (a digit left behind is a parse error).
- the unsigned and negative forms beside it: `1e3 / 1000` is exactly 1, `1e-3` compiles.
- failure path: `1e+`, `1e++3`, `1e+ 3` are refused.
- exhaustion / reconfiguration / audio-thread paths do not apply to a compile-time number scanner:
  there is no buffer, no state and no thread here. The existing slots of this test file cover the
  command and layer paths that consume the compiled program (`formulaSetDrivesTheModulator`,
  `repeatingAnUnchangedEditRecordsNoUndoStep`, `aNoteRestartsAFollowingModulator`), and they still
  pass.
- platform: no new API. `QChar`, `QStringLiteral` and `QString::toDouble` are Qt 5.15-safe, so the
  Qt 5 / MSVC lanes build the same code.

The test is deterministic: it compiles fixed strings and evaluates them; no clock, no sleep, no
thread.

## Evidence — exact commands and EXIT codes

`LOGS=/home/kruzzzzy/.config/kads/zene/state/runs/5171.r1/logs`

| step | command | EXIT | log |
|---|---|---|---|
| probe, before the fix | `c++ -std=gnu++20 -fPIC -O1 -DQT_CORE_LIB -I "$W/build/src" -I "$W" -I "$W/include" -isystem /usr/include/qt6/QtCore -isystem /usr/include/qt6 -o probe probe.cpp src/core/ModulationFormula.cpp -lQt6Core` then `./probe`, with `W` the worktree | 0 / 0 | `probe-13-before.log` |
| RED build | `cmake --build build --target ModulatorToolsTest -j4 > $LOGS/build-01-red.log 2>&1` | 0 | build-01-red.log |
| **RED run** | `cd build/tests && ctest -R '^ModulatorToolsTest$' --output-on-failure > $LOGS/test-02-red.log 2>&1` | **8** | test-02-red.log |
| GREEN build | `cmake --build build --target zene ModulatorToolsTest -j4 > $LOGS/build-03-green.log 2>&1` | 0 | build-03-green.log |
| **GREEN run** | `cd build/tests && ctest -R '^ModulatorToolsTest$' --output-on-failure > $LOGS/test-04-green.log 2>&1` | **0** | test-04-green.log |
| family build | `cmake --build build --target ModulationLayerValueTest ModulationLayerTest ModulationAudioViewTest ControlModulatorCommandsTest ModulationLayerProjectRoundTripTest ModulationRateTest ModulatorPanelTest -j4 > $LOGS/build-06-family.log 2>&1` | 0 | build-06-family.log |
| **family run** | `cd build/tests && ctest -R 'Modulat' --output-on-failure > $LOGS/test-22-family-final.log 2>&1` | **0** (8/8) | test-22-family-final.log |
| probe, after the fix | same compile with the fix, then `./probe` | 0 / 0 | `probe-14-after.log` |
| probe, edge matrix after the fix | the same compile with `probe2.cpp`, then `./probe2` | 0 / 0 | `probe-24-edge-after.log` |

The first family run (`test-05-family-green.log`, EXIT 8) was 7 "Not Run": those test executables had
never been built. `build-06-family.log` built them, and `test-07-family-green.log` (EXIT 0) and the
final `test-22-family-final.log` (EXIT 0) are the real runs.

### 4b — the test catches the bug

| step | command | EXIT | log |
|---|---|---|---|
| save the product diff | `git diff -- src/core/ModulationFormula.cpp > $LOGS/fix.patch` | 0 | fix.patch |
| revert it | `git apply -R $LOGS/fix.patch` | 0 | — |
| rebuild | `cmake --build build --target zene ModulatorToolsTest -j4 > $LOGS/build-18-red-final.log 2>&1` | 0 | build-18-red-final.log |
| **run, fix reverted — must FAIL** | `cd build/tests && ctest -R '^ModulatorToolsTest$' --output-on-failure > $LOGS/test-19-red-final.log 2>&1` | **8** | test-19-red-final.log: `FAIL!  : ModulatorToolsTest::aSignedExponentIsReadWhole() 'compiles(QStringLiteral("1e+3"))' returned FALSE`; `Totals: 8 passed, 1 failed` |
| restore it | `git apply $LOGS/fix.patch` | 0 | — |
| rebuild | `cmake --build build --target zene ModulatorToolsTest -j4 > $LOGS/build-20-restored.log 2>&1` | 0 | build-20-restored.log |
| **run, fix restored — must PASS** | `cd build/tests && ctest -R '^ModulatorToolsTest$' --output-on-failure > $LOGS/test-21-green-restored.log 2>&1` | **0** | test-21-green-restored.log |

An earlier 4b cycle on the same logic (before a comment-alignment edit) is in
`build-08-red-reverted.log` EXIT 0, `test-09-red-reverted.log` EXIT 8, `build-10-reapplied.log`
EXIT 0, `test-11-green-reapplied.log` EXIT 0. The slot-level output of the final tree is
`test-12-slots.log` (`Totals: 9 passed, 0 failed, 0 skipped`).

### Gates

`FEATURE_CHECK_LOG_DIR=$LOGS/gate-logs python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-5171 > $LOGS/gates-23-final.log 2>&1` — **EXIT 0**

```
feature-check kads-5171 (base 3f0657056, 2 changed files; logs in .../logs/gate-logs)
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

- **The regression test FAILS with the product change reverted and PASSES with it.** Yes:
  `test-19-red-final.log` EXIT **8** with `fix.patch` reversed (`aSignedExponentIsReadWhole` fails on
  `compiles("1e+3")`), `test-21-green-restored.log` EXIT **0** with it applied. `git apply -R` and
  `git apply` both exited 0, so the tree really was in each state.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It compiles literal strings
  and evaluates the resulting program through `compileFormula`/`evaluateFormula`; it reads no clock,
  injects no timestamp, sleeps nowhere and starts no thread. Repeated runs of the same binary reported
  the same totals (`test-12-slots.log`, `Totals: 9 passed, 0 failed`), and the three RED runs all failed
  on the same assertion and nothing else (`test-02-red.log`, `test-09-red-reverted.log`,
  `test-19-red-final.log`).
- **The fix is at the cause and complete: every caller and sibling was checked and stays consistent.**
  `exponentAhead()`/`number()` are the single place a number is scanned; `digitAt()` is shared with the
  mantissa loop and unchanged. `compileFormula`'s three call sites are listed above and need no change:
  `ControlCommandsModulatorTools.cpp:135` refuses a bad formula before it writes, and
  `ModulationLayer.cpp:238` only treats a failure as an empty program. The sign handling is now
  symmetric for `+` and `-`, which is the defect class the finding names. `evaluateFormula` and the
  `FormulaProgram` type (constants still held as `float`, still range-checked) are untouched.
- **No collateral damage.** Measured, not argued: the probe prints the same parse result and value for
  every literal it printed before the fix except the three newly accepted `1e+…` forms
  (`probe-13-before.log` vs `probe-14-after.log`); `1e`, `1e+`, `1e100` are still refused. No saved
  data changes shape: formulas are saved as their text, and a text that used to be refused could not
  have been stored by `modulator.formula_set` anyway; a hand-edited project carrying `1e+3` now
  compiles instead of silently reading as an empty program. The only limit in play is cluster 3265's
  float-range check, which is untouched: it still refuses `1e100` (`character 6`) and refuses the
  now-accepted `1e+100` at `character 7` (`probe-24-edge-after.log`). No limit was added, so no other
  caller can be rejected by one. The constant `e` is unaffected too: `e+3` still parses as Euler + 3
  (three ops, `probe-24-edge-after.log`), so a formula that adds to `e` keeps its meaning.
- **ALREADY-FIXED / FALSE-POSITIVE evidence (answered because half the finding is not real).** The
  reported mechanism does not exist at `src/core/ModulationFormula.cpp:201`: the slice starts at
  `start`, so `m_pos += 2` loses nothing; `1e3` and `1e30` read whole, which
  `positiveExponentsAreReadWhole` (`tests/src/core/ModulatorToolsTest.cpp:138`) asserts and which
  passed before my change (`test-02-red.log`). The real defect in the same lines — `+` never accepted
  as an exponent sign — is what this branch fixes, with the RED/GREEN proof above.

## Other findings

- `number()` still accepts a lone `.` as a number candidate (`. ` reaches `toDouble`, fails, and is
  reported as "a malformed number"). It is refused, so it is not a defect, just a wider scan than the
  grammar needs. Not changed here.
- The finding's line numbers (`191-195`) were stale; on this branch the scanner is at
  `src/core/ModulationFormula.cpp:180-207` (the exponent scan is `:182-198`).
