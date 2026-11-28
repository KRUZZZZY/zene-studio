FIXED

# Cluster new-p21-151: the envelope graph's amount toggle dropped a partially set amount to zero

`EnvelopeGraph::toggleAmountModel()` treats the envelope amount as an on/off switch. Cluster
new-p11-96 replaced the inherited condition `< 1.0f ? 1.0f : 0.0f` with `== 0.0f ? 1.0f : 0.0f`
so that a *negative* amount (the model is bipolar, −1…1) is switched off instead of being turned
into a full positive amount. That replacement also changed every positive partial amount: a click
at 0.5 set the amount to 0 and threw the user's value away, where the inherited behaviour and the
sibling LFO graph both snap an amount below full up to full. The condition now keeps both rules:
a negative amount (or an already full one) switches off, anything below full switches on at full.

## Evidence in the product files

- `src/gui/instrument/EnvelopeGraph.cpp:249-260` — `toggleAmountModel()`. Before this fix `:254`
  was `amountModel.setValue(amountModel.value() == 0.0f ? 1.0f : 0.0f);` (introduced by
  `b598d038ee`, cluster new-p11-96). It is now `:258-259`:
  `const float value = amountModel.value();` /
  `amountModel.setValue(value < 0.0f || value >= 1.0f ? 0.0f : 1.0f);`, with the two rules named
  in the comment at `:254-257`.
- `src/core/EnvelopeAndLfoParameters.cpp:112` — `m_amountModel(0.f, -1.f, 1.f, 0.005f, …)`: the
  amount is bipolar, which is why a negative value exists at all and why new-p11-96 changed the
  condition. `:132` sets its centre value to 0, and the same range backs the graph's own drawing
  (`src/gui/instrument/EnvelopeGraph.cpp:117`).
- `src/gui/instrument/LfoGraph.cpp:187-194` — the sibling toggle still reads
  `lfoAmountModel.value() < 1.0 ? 1.0 : 0.0`, i.e. the inherited rule this finding asks for. My
  change makes the envelope graph agree with that sibling on every amount of 0 and above; the
  negative case keeps the new-p11-96 decision (`docs/qwen-fixes-2026-10/cluster-new-p11-96.md:5`),
  whose regression `tests/src/gui/EnvelopeGraphTest.cpp:70-84` still passes.
- `src/gui/instrument/EnvelopeGraph.cpp:60-63` — `mousePressEvent()` is the only caller of
  `toggleAmountModel()`. The other path into the amount model is the AMT knob of
  `EnvelopeAndLfoView`, which writes the model directly and is untouched by this change.

## Regression test

`tests/src/gui/EnvelopeGraphTest.cpp:86-103` — `leftClickTurnsPartialAmountOnFully()`, in the file
that already holds the new-p11-96 case. It binds a stack `EnvelopeAndLfoParameters` to a stack
`EnvelopeGraph`, sets the amount to 0.5, sends a real left click (`QTest::mouseClick`) and expects
1.0, then clicks again and expects 0.0.

| Test | Path it covers | Exit without the fix | Exit with it |
| --- | --- | ---: | ---: |
| `leftClickTurnsPartialAmountOnFully` (`:88`) | normal path: a partial positive amount goes to full, a full amount goes off | 8 (ctest; `Actual 0`, `Expected 1`, `EnvelopeGraphTest.cpp:98`) | 0 |
| `leftClickTurnsOffNegativeAmount` (`:70`, new-p11-96) | the negative amount stays switched off, then 0 enables | 0 | 0 |
| `convolve*`, `setRange*`, `constructor*`, `regrow*` (`:105-217`) | unchanged graph behaviour in the same binary | 0 | 0 |

Test matrix run for this change:

| Path | Case | Where it ran |
| --- | --- | --- |
| normal | amount 0.5, click → 1.0, click → 0.0 | `leftClickTurnsPartialAmountOnFully` |
| failure (regression of the prior decision) | amount −0.5, click → 0.0, click → 1.0 | `leftClickTurnsOffNegativeAmount` |
| exhaustion (range ends) | amount 0.0 → 1.0 (the model's max) → 0.0; the model clamps at ±1, so no value can exceed full | both cases above |
| reconfiguration | the widget is re-bound with `setModel()` in every case above; the toggle holds no state, so a rebind changes nothing | `EnvelopeGraphTest`, all slots |
| audio thread | GUI-only click handler; no allocation, lock, wait, log or signal added, nothing on the render path | design + `gate-1-feature-check.log` |
| platform | `QTest::mouseClick`/`QCOMPARE` and a plain float comparison: Qt 5.15- and Qt 6-compatible, no Qt-6-only API, no platform-specific path | build and ctest below |

Determinism: no wall clock, sleeps, timers, threads or files. The amount values (0.5, −0.5, 0, 1)
are injected through the model, and the click is a synchronous `QTest::mouseClick` on a shown
widget under the offscreen platform.

Realtime/undo: the change is one float comparison and a model write in a GUI click handler. It
touches no process/render code, allocates nothing, and adds no command, so the
`ControlCommandsSnapshot` canary is untouched. No journal entry is added or removed: one click is
still one model change, and a model set is not an undo step of its own.

## Commands and exit codes

Log folder (`LOG`): `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-151.r1/logs`.
All build commands ran in the worktree; every `ctest` ran from `build/tests`.

| Step | Command | EXIT |
| --- | --- | ---: |
| targets present | `cmake --build build --target help` → `help-1.log` | 0 |
| RED build | `cmake --build build --target EnvelopeGraphTest -j4` → `build-1-red.log` | 0 |
| RED run | `ctest -R '^EnvelopeGraphTest$' --output-on-failure` → `test-1-red.log` | 8 |
| GREEN build | `cmake --build build --target zene EnvelopeGraphTest -j4` → `build-2-green.log` | 0 |
| GREEN run, family, first attempt | `ctest -R '^(EnvelopeGraphTest\|LfoGraphTest\|EnvelopeAndLfoParametersTest)$' --output-on-failure` → `test-2-green.log` | 8 (the two siblings were `Not Run`: their binaries were not built in this tree) |
| family build | `cmake --build build --target LfoGraphTest EnvelopeAndLfoParametersTest -j4` → `build-3-family.log` | 0 |
| GREEN run, family | `ctest -R '^(EnvelopeGraphTest\|LfoGraphTest\|EnvelopeAndLfoParametersTest)$' --output-on-failure` → `test-3-green-family.log` | 0 (3 of 3 passed) |

### Proof that the test catches the bug (procedure 4b)

| Step | Command | EXIT |
| --- | --- | ---: |
| save the product patch | `git diff -- src/gui/instrument/EnvelopeGraph.cpp > LOG/fix.patch` | 0 |
| revert it | `git apply -R LOG/fix.patch` | 0 |
| rebuild reverted | `cmake --build build --target zene EnvelopeGraphTest -j4` → `build-4-reverted.log` | 0 |
| run reverted | `ctest -R '^EnvelopeGraphTest$' --output-on-failure` → `test-4-red-reverted.log` | 8 (`FAIL! leftClickTurnsPartialAmountOnFully`, `Actual 0`, `Expected 1`, `:98`) |
| restore | `git apply LOG/fix.patch` | 0 |
| rebuild restored | `cmake --build build --target zene EnvelopeGraphTest -j4` → `build-5-reapplied.log` | 0 |
| run restored | `ctest -R '^(EnvelopeGraphTest\|LfoGraphTest\|EnvelopeAndLfoParametersTest)$' --output-on-failure` → `test-5-green-reapplied.log` | 0 (3 of 3 passed) |

The first RED run (`test-1-red.log`) failed on the same slot with `Actual 0`, `Expected 1` at
`tests/src/gui/EnvelopeGraphTest.cpp:98`, so the test is red on both the original code and the
reverted code, and green only with the fix.

## GUI harness

The changed GUI entry point is the click on the `EnvelopeGraph` widget.

| Step | Command | EXIT |
| --- | --- | ---: |
| harness | `QT_QPA_PLATFORM=offscreen python3 control-shell.py <worktree>/build/zene LOG/gui` (run in `tests/`) → `gui-harness-1.log` | 0 (`PASS: shell control-surface driver (every check held)`) |
| screenshot sha256 | `sha256sum LOG/gui/shell-arrange.png` | 0 |

The harness boots this tree's `build/zene`, drives it over the control socket and renders the three
views at the working size; the screenshots are `LOG/gui/shell-{arrange,mix,edit}.png`. The arrange
image is `c7598d2a2900a0d21aa1dec4ac79981b58ae01346bfd91c56d24456fcb7d0e8c`.

Limitation, stated rather than papered over: the graph itself cannot be reached over the control
socket. There is no pointer command, and the widget only exists inside a plug-in instrument editor,
whose modules are not built in this build tree (`build/plugins/TripleOscillator/` holds only
`CMakeFiles/`; `track.add {instrument: "tripleoscillator"}` refuses with "'tripleoscillator' is not
one here", and the catalogue holds 10 LADSPA effects only — `gui-probe-1.log`, `gui-probe-2.log`).
I did not set `LMMS_PLUGIN_DIR` to work around it. The widget click therefore is driven by the Qt
regression itself: `leftClickTurnsPartialAmountOnFully` sends a real `QTest::mouseClick` to the
shown `EnvelopeGraph` and checks the resulting amount, which is the same signal
`mousePressEvent()` → `toggleAmountModel()` path the user drives.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` →
`gate-1-feature-check.log` (before this report existed) and `gate-2-feature-check.log` (final tree,
this report included), both **EXIT 0**:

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
```

Registration: `tests/upstream-modifications.txt:1434` keeps the inherited
`src/gui/instrument/EnvelopeGraph.cpp` entry and its reason, updated to name both rules. No new
product or test file, so `tests/fork-sources.txt` and `tests/all-sources.txt` are unchanged (the
test source is already listed at `tests/all-sources.txt:3476`).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `build-4-reverted.log` EXIT 0, `test-4-red-reverted.log` EXIT 8 with `Actual 0`, `Expected 1`.
  Restored: `build-5-reapplied.log` EXIT 0, `test-5-green-reapplied.log` EXIT 0 (3 of 3 passed).
  The patch used for both directions is `LOG/fix.patch`, product file only.
- **The test is deterministic.** No wall clock, sleep, timer, thread or race: it sets the amount
  to 0.5 through `EnvelopeAndLfoParameters::getAmountModel()` and clicks the shown widget with
  `QTest::mouseClick`; the only inputs are the injected model value and the button. The engine is
  initialised once by `initTestCase()` and destroyed by `cleanupTestCase()`, as in the file's
  existing cases.
- **The fix is at the cause and complete.** The cause is the condition at
  `src/gui/instrument/EnvelopeGraph.cpp:254` (before the fix); it is replaced, not worked around.
  Callers: `mousePressEvent()` (`:60-63`) is the only one. Siblings checked:
  `LfoGraph::toggleAmountModel()` (`src/gui/instrument/LfoGraph.cpp:187-194`) uses the inherited
  `< 1.0 → 1.0` rule, and the envelope graph now agrees with it for every amount of 0 and above;
  the negative case keeps new-p11-96's rule, whose test still passes. The wider type:
  `m_amountModel` is `FloatModel` with range −1…1 (`src/core/EnvelopeAndLfoParameters.cpp:112`),
  centre 0 (`:132`), so `>= 1.0f` can only be the full amount and nothing can exceed it.
- **No collateral damage.** No save/load, project format, command or undo path is touched: the
  change writes the same model a knob writes. The prior decision's test
  (`leftClickTurnsOffNegativeAmount`) and the rest of `EnvelopeGraphTest` still pass, as do
  `LfoGraphTest` and `EnvelopeAndLfoParametersTest` (`test-5-green-reapplied.log`, 3 of 3). No
  limit or check was added, so no other caller can be rejected by it.
- **Verdict is FIXED**, so there is no ALREADY-FIXED/FALSE-POSITIVE citation to give. The
  competing claim that the current code was intended (new-p11-96's report line 5) covers the
  negative amount only; it does not claim that a positive partial amount should become 0, and the
  inherited upstream rule plus the LFO sibling both say the opposite.

## Other findings

- `EnvelopeGraph::toggleAmountModel()` (`src/gui/instrument/EnvelopeGraph.cpp:251-252`) dereferences
  `castModel<EnvelopeAndLfoParameters>()` without a null check, while the sibling
  `LfoGraph::toggleAmountModel()` got that guard in cluster new-p9-252
  (`tests/upstream-modifications.txt:2355`). A click before binding the model, or after
  `unsetModel()`, is a null dereference. Out of scope for this finding, so it is left as it is.
- `LfoGraph::toggleAmountModel()` (`src/gui/instrument/LfoGraph.cpp:187-194`) still turns a
  negative LFO amount into a full positive one — exactly the behaviour new-p11-96 removed from the
  envelope graph, and its model is bipolar too
  (`src/core/EnvelopeAndLfoParameters.cpp:119`). A candidate finding; not changed here because
  behaviour outside this bug must not move.
