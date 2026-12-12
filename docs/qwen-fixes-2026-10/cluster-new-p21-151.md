FIXED

# Cluster new-p21-151: the envelope graph's amount toggle dropped a partially set amount to zero

`EnvelopeGraph::toggleAmountModel()` treats the envelope amount as an on/off switch. Cluster
new-p11-96 replaced the inherited condition `< 1.0f ? 1.0f : 0.0f` with `== 0.0f ? 1.0f : 0.0f`
so that a *negative* amount (the model is bipolar, −1…1) is switched off instead of being turned
into a full positive amount. That replacement also changed every positive partial amount: a click
at 0.5 set the amount to 0 and threw the user's value away, where the inherited behaviour and the
sibling LFO graph both snap an amount below full up to full. The condition now keeps both rules:
a negative amount (or an already full one) switches off, anything below full switches on at full.

## The visual record of the changed interaction (round-1 send-back point 1)

`docs/ui-logs/new-p21-151/envelope-amount-click.png` is committed **inside the worktree** (the
round-1 proof directory was read-only for the reviewer, so nothing needed for the review lives
outside the repository now). It is one image: the real `EnvelopeAndLfoView` rendered by the test
at 0.50 before the click and at 1.00 after it, each half captioned with the amount its model held
at capture time. sha256 `acb742e8c7dce595afca16d5c26d95c04ae0f145dfe124780d19994ce2016112`,
73,185 bytes.

How it is produced, reproducibly, by the regression test itself:

```
cd build/tests
ZENE_ENVELOPE_GRAPH_SHOTS=<worktree>/docs/ui-logs/new-p21-151 \
  ./EnvelopeGraphTest leftClickTurnsPartialAmountOnFully        # EXIT 0
```

`leftClickTurnsPartialAmountOnFully` (`tests/src/gui/EnvelopeGraphTest.cpp:133-159`) does exactly
the sequence in the picture: it binds a stack `EnvelopeAndLfoParameters` to a real
`EnvelopeAndLfoView`, finds the graph widget inside it (`view.findChild<EnvelopeGraph*>()`), sets
the amount to 0.5, renders the view (`doubledRender`, `:69-73`), sends a real `QTest::mouseClick`
to the graph, checks that the model is now 1.0, renders again, and then writes the two renders
side by side with their captions (`saveAmountPair`, `:79-104`). The captures sit between the same
statements that assert the fix: the image cannot show "1.00 after the click" unless the click
really moved the model, and `QVERIFY(before != after)` (`:151`) additionally requires that the
widget's own drawing changed, not only the model.

What the two halves show: the envelope graph draws its amount as the line colour, interpolated
from `m_noAmountColor` to `m_fullAmountColor` by `|amount|`
(`src/gui/instrument/EnvelopeGraph.cpp:211-212`), so the left half's envelope is muted and the
right half's is full; the AMT knob the click writes to sits at the right of the graph row in both
halves. The render is written only when the driver names a directory in
`ZENE_ENVELOPE_GRAPH_SHOTS`; a plain `ctest` run writes no file, and nothing in the test reads the
clock, sleeps, waits on an event loop or depends on a display (offscreen platform, synchronous
`grab()`).

This replaces the round-1 artifact: `tests/control-shell.py:107-120` renders the shell's arrange,
mix and edit views and drives shell checks only, so those images never contained the graph.

## Evidence in the product files

- `src/gui/instrument/EnvelopeGraph.cpp:249-260` — `toggleAmountModel()`. Before this fix `:254`
  was `amountModel.setValue(amountModel.value() == 0.0f ? 1.0f : 0.0f);` (introduced by
  `b598d038ee`, cluster new-p11-96). It is now `:258-259`:
  `const float value = amountModel.value();` /
  `amountModel.setValue(value < 0.0f || value >= 1.0f ? 0.0f : 1.0f);`, with the two rules named
  in the comment at `:254-257`.
- `src/core/EnvelopeAndLfoParameters.cpp:112` — `m_amountModel(0.f, -1.f, 1.f, 0.005f, …)`: the
  amount is bipolar, which is why a negative value exists at all and why new-p11-96 changed the
  condition. `:132` sets its centre value to 0.
- `src/gui/instrument/LfoGraph.cpp:187-194` — the sibling toggle still reads
  `lfoAmountModel.value() < 1.0 ? 1.0 : 0.0`, i.e. the inherited rule this finding asks for. My
  change makes the envelope graph agree with that sibling on every amount of 0 and above; the
  negative case keeps the new-p11-96 decision (`docs/qwen-fixes-2026-10/cluster-new-p11-96.md:5`),
  whose regression `tests/src/gui/EnvelopeGraphTest.cpp:114-130` still passes.
- `src/gui/instrument/EnvelopeGraph.cpp:60-63` — `mousePressEvent()` is the only caller of
  `toggleAmountModel()`. The other path into the amount model is the AMT knob of
  `EnvelopeAndLfoView`, which writes the model directly and is untouched by this change.

## Regression test

`tests/src/gui/EnvelopeGraphTest.cpp:133` — `leftClickTurnsPartialAmountOnFully()`, in the file that
already holds the new-p11-96 case, driving the graph inside the view that hosts it.

| Test | Path it covers | Exit without the fix | Exit with it |
| --- | --- | ---: | ---: |
| `leftClickTurnsPartialAmountOnFully` (`:133`) | normal path: a partial positive amount goes to full, a full amount goes off; the render changes with it | 8 (ctest; `Actual 0`, `Expected 1`, `EnvelopeGraphTest.cpp:148`) | 0 |
| `leftClickTurnsOffNegativeAmount` (`:114`, new-p11-96) | the negative amount stays switched off, then 0 enables | 0 | 0 |
| `convolve*`, `setRange*`, `constructor*`, `regrow*` | unchanged graph behaviour in the same binary | 0 | 0 |

Test matrix:

| Path | Case | Where it ran |
| --- | --- | --- |
| normal | amount 0.5, click → 1.0, view re-rendered, click → 0.0 | `leftClickTurnsPartialAmountOnFully` |
| failure (regression of the prior decision) | amount −0.5, click → 0.0, click → 1.0 | `leftClickTurnsOffNegativeAmount` |
| exhaustion (range ends) | amount 0.0 → 1.0 (the model's max) → 0.0; the model clamps at ±1 | both cases above |
| reconfiguration | the view is re-bound with `setModel()` in every case; the toggle keeps no state | `EnvelopeGraphTest`, all slots |
| audio thread | GUI-only click handler; no allocation, lock, wait, log or signal added, nothing on the render path | design + `gate-2-feature-check.log` |
| platform | `QTest::mouseClick`, `QCOMPARE`, `QWidget::grab`, `QImage`/`QPainter`: Qt 5.15- and Qt 6-compatible, no Qt-6-only API, no platform-specific path | build and ctest below |

Determinism: no wall clock, sleep, timer, thread or race. The amount (0.5, −0.5, 0, 1) is injected
through the model, the click is a synchronous `QTest::mouseClick`, and the render is a synchronous
`QWidget::grab()` under the offscreen platform. The image bytes are not bit-reproducible across
machines (font and pixmap caches affect antialiasing); the assertions and the state they check are.

Realtime/undo: the change is one float comparison and a model write in a GUI click handler. It
touches no process/render code, allocates nothing, and adds no command, so the
`ControlCommandsSnapshot` canary is untouched. No journal entry is added or removed: one click is
still one model change, and a model set is not an undo step of its own.

## Commands and exit codes

Log folder (`LOG`): `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-151.r2/logs`.
All builds ran in the worktree; every `ctest` ran from `build/tests`.

| Step | Command | EXIT |
| --- | --- | ---: |
| capture build | `cmake --build build --target EnvelopeGraphTest -j4` → `build-1-capture.log` | 0 |
| first capture attempt | `ZENE_ENVELOPE_GRAPH_SHOTS=<worktree>/docs/ui-logs/new-p21-151 ./EnvelopeGraphTest leftClickTurnsPartialAmountOnFully` → `capture-1.log` | 1 (`saveRender(...) returned FALSE` at `:117`, the helper's name at that point: the target directory did not exist) |
| capture build, after `mkpath` | `cmake --build build --target EnvelopeGraphTest -j4` → `build-2-capture.log` | 0 |
| capture | same command → `capture-2.log` | 0 (two per-state PNGs written) |
| family | `ctest -R '^(EnvelopeGraphTest\|LfoGraphTest\|EnvelopeAndLfoParametersTest)$' --output-on-failure` → `test-2-capture-family.log` | 0 (3 of 3) |
| pair-image build | `cmake --build build --target EnvelopeGraphTest -j4` → `build-4-pair.log` | 0 |
| pair image | same capture command → `capture-4.log` | 0 (`pair saved: …/envelope-amount-click.png`) |
| family | `ctest -R '^(EnvelopeGraphTest\|LfoGraphTest\|EnvelopeAndLfoParametersTest)$'` → `test-4-pair-family.log` | 0 (3 of 3) |

The two per-state PNGs from the intermediate step were deleted; the committed artifact is the pair
image.

### Proof that the test catches the bug (procedure 4b)

The product fix is committed (`15a2fc4ff5`), so the patch comes from that commit rather than from
the working tree: `git diff 15a2fc4ff5^ 15a2fc4ff5 -- src/gui/instrument/EnvelopeGraph.cpp`.

| Step | Command | EXIT |
| --- | --- | ---: |
| save the product patch | `git diff 15a2fc4ff5^ 15a2fc4ff5 -- src/gui/instrument/EnvelopeGraph.cpp > LOG/fix.patch` | 0 (870 bytes) |
| revert it in the tree | `git apply -R LOG/fix.patch` | 0 (`1 insertion(+), 6 deletions(-)` — back to `== 0.0f ? 1.0f : 0.0f`) |
| rebuild reverted | `cmake --build build --target zene EnvelopeGraphTest -j4` → `build-5-reverted.log` | 0 |
| run reverted | `ctest -R '^EnvelopeGraphTest$' --output-on-failure` → `test-5-red-reverted.log` | 8 (`FAIL! leftClickTurnsPartialAmountOnFully`, `Actual 0`, `Expected 1`, `:148`) |
| restore | `git apply LOG/fix.patch` | 0 (`git diff --quiet -- src/gui/instrument/EnvelopeGraph.cpp` → 0) |
| rebuild restored | `cmake --build build --target zene EnvelopeGraphTest -j4` → `build-6-reapplied.log` | 0 |
| run restored | `ctest -R '^(EnvelopeGraphTest\|LfoGraphTest\|EnvelopeAndLfoParametersTest)$' --output-on-failure` → `test-6-green-reapplied.log` | 0 (3 of 3 passed) |
| capture, final | `ZENE_ENVELOPE_GRAPH_SHOTS=<worktree>/docs/ui-logs/new-p21-151 ./EnvelopeGraphTest leftClickTurnsPartialAmountOnFully` → `capture-5-final.log` | 0 (`pair saved: …/envelope-amount-click.png`) |

## GUI harness

| Step | Command | EXIT |
| --- | --- | ---: |
| harness | `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py <worktree>/build/zene LOG/gui` → `gui-harness-1.log` | 0 (`PASS: shell control-surface driver (every check held)`) |

The harness boots this tree's `build/zene` and drives it over the control socket. It cannot click
the graph: there is no pointer command, and the widget only exists inside a plug-in instrument
editor, whose modules are not built in this build tree (`build/plugins/TripleOscillator/` holds
only `CMakeFiles/`; `track.add {instrument: "tripleoscillator"}` refuses with "'tripleoscillator'
is not one here"). I did not set `LMMS_PLUGIN_DIR` to work around that. The graph click is driven
by the regression test on the real widget, which is what the committed pair image renders.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` →
`gate-2-feature-check.log`, **EXIT 0**:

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
`src/gui/instrument/EnvelopeGraph.cpp` entry and its reason; `:1435` declares the committed PNG
(`docs/ui-logs/new-p21-151/envelope-amount-click.png`, 73 KB, under the 1 MiB evidence cap). No new
product or test file, so `tests/fork-sources.txt` and `tests/all-sources.txt` are unchanged (the
test source is already listed at `tests/all-sources.txt:3476`).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `build-5-reverted.log` EXIT 0, `test-5-red-reverted.log` EXIT 8 (`Actual 0`, `Expected 1`,
  `:148`). Restored: `build-6-reapplied.log` EXIT 0, `test-6-green-reapplied.log` EXIT 0 (3 of 3).
  The reversal used the committed product hunk, and `git diff --quiet` over the product file
  returned 0 after the restore.
- **The test is deterministic.** No wall clock, sleep, timer, thread or event-loop wait: the
  amount is injected through the model, the click is a synchronous `QTest::mouseClick`, and the
  render is a synchronous `QWidget::grab()` on the offscreen platform. The only conditional
  behaviour is the artifact write, keyed on `ZENE_ENVELOPE_GRAPH_SHOTS`, which a plain `ctest` run
  leaves unset.
- **The fix is at the cause and complete.** The cause is the condition at
  `src/gui/instrument/EnvelopeGraph.cpp:254` (before the fix); it is replaced, not worked around.
  Callers: `mousePressEvent()` (`:60-63`) is the only one. Siblings: `LfoGraph::toggleAmountModel()`
  (`src/gui/instrument/LfoGraph.cpp:187-194`) uses the inherited `< 1.0 → 1.0` rule, and the
  envelope graph now agrees with it for every amount of 0 and above; the negative case keeps
  new-p11-96's rule, whose test still passes. The wider type: `m_amountModel` is a `FloatModel`
  with range −1…1 (`src/core/EnvelopeAndLfoParameters.cpp:112`), centre 0 (`:132`), so `>= 1.0f`
  can only be the full amount.
- **No collateral damage.** No save/load, project format, command or undo path is touched: the
  change writes the same model a knob writes. The prior decision's test
  (`leftClickTurnsOffNegativeAmount`) and the rest of `EnvelopeGraphTest` still pass, as do
  `LfoGraphTest` and `EnvelopeAndLfoParametersTest` (`test-6-green-reapplied.log`, 3 of 3). No
  limit or check was added, so no other caller can be rejected by it. The committed image is
  evidence only; it is not loaded by any product or test code.
- **Verdict is FIXED**, so there is no ALREADY-FIXED/FALSE-POSITIVE citation to give. The
  competing claim that the current code was intended (new-p11-96's report line 5) covers the
  negative amount only; it does not claim that a positive partial amount should become 0, and the
  inherited upstream rule plus the LFO sibling both say the opposite.

## Round-1 send-back points

1. *The screenshot showed the arrange view, not the envelope graph.* Replaced by the committed
   pair image described above, produced by the test that performs the click sequence.
2. *The original proof directory was read-only in the review environment.* The visual artifact and
   its registration line are in the worktree; the image path in the proof manifest is
   repository-relative and committed. Only the run logs stay in the run folder.
3. *The pre-existing untracked `Testing/` directory remains in the worktree.* There is no
   `Testing/` at the worktree root: `git status --short --untracked-files=all` printed nothing,
   and `ls -ld Testing` reports "No such file or directory". The python cache my own harness runs
   created (`tests/__pycache__/`, git-ignored) was deleted. `build/Testing` and
   `build/tests/Testing` are ctest's scratch inside the git-ignored build tree.

## Other findings

- `EnvelopeGraph::toggleAmountModel()` (`src/gui/instrument/EnvelopeGraph.cpp:251-252`) dereferences
  `castModel<EnvelopeAndLfoParameters>()` without a null check, while the sibling
  `LfoGraph::toggleAmountModel()` got that guard in cluster new-p9-252
  (`tests/upstream-modifications.txt:2355`). Out of scope for this finding.
- `LfoGraph::toggleAmountModel()` (`src/gui/instrument/LfoGraph.cpp:187-194`) still turns a
  negative LFO amount into a full positive one — the behaviour new-p11-96 removed from the
  envelope graph — and its model is bipolar too
  (`src/core/EnvelopeAndLfoParameters.cpp:119`). A candidate finding; not changed here.
- The render of the pair image differs slightly in bytes between runs (`8b505d26…` for the first
  build, `acb742e8…` after the rebuild): font and pixmap caches affect antialiasing. The image is
  illustrative; the assertions are what guard the fix.
