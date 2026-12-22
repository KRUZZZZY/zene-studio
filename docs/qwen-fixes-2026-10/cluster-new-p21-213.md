FALSE-POSITIVE

# new-p21-213: LadspaPortDialog is never deleted on close

## Verdict

FALSE-POSITIVE. The finding assumed a heap-allocated modal dialog with no
owner that needs `Qt::WA_DeleteOnClose`. In current code the only production
caller stack-allocates the dialog and blocks in `exec()`, so RAII destroys
the dialog (and its parented table widget) deterministically when
`showPorts()` returns. There is no leak path, and adding
`Qt::WA_DeleteOnClose` in the constructor would be actively harmful: it would
delete the stack-allocated dialog during `close()`/`exec()`, leaving
`exec()` and the stack destructor operating on freed memory (UB/double-free)
in both production and the existing tests. No product code changed.

## Evidence (verified by reading the current tree this session)

- `plugins/LadspaBrowser/LadspaBrowser.cpp:185-189` — the sole production
  caller uses stack ownership:
  `LadspaPortDialog ports( _key );` followed by `ports.exec();`.
  Destruction runs when `showPorts()` returns. Entry point is the
  double-click connect at `plugins/LadspaBrowser/LadspaBrowser.cpp:175-176`.
- `plugins/LadspaBrowser/LadspaPortDialog.cpp:60` — constructor
  `LadspaPortDialog::LadspaPortDialog( const ladspa_key_t & _key )`;
  line 66 only `setModal( true );` (no `WA_DeleteOnClose`, correctly).
- `plugins/LadspaBrowser/LadspaPortDialog.cpp:68` — layout parented:
  `new QVBoxLayout(this)`.
- `plugins/LadspaBrowser/LadspaPortDialog.cpp:74` — table parented:
  `new QTableWidget(pc, 7, this)`, so the default destructor deletes it
  with the dialog.
- `plugins/LadspaBrowser/LadspaPortDialog.h:43` —
  `~LadspaPortDialog() override = default;` relies on QObject child
  deletion, which stack destruction triggers.
- `tests/src/gui/LadspaPortDialogTest.cpp:50` and `:62` — tests also
  stack-allocate (`LadspaPortDialog dialog{m_key};`).
- fff grep `LadspaPortDialog` (this session): every production and test
  usage is the stack allocations above.
- fff grep `new LadspaPortDialog` (this session): 0 exact matches — no
  heap caller exists that could leak.
- fff grep `showPorts` (this session): only the connect at
  `LadspaBrowser.cpp:175-176`, the definition at `:185`, and the
  declaration at `plugins/LadspaBrowser/LadspaBrowser.h:53`.

## No regression test (FALSE-POSITIVE)

Procedure step 2/3 (regression test that fails without the fix) applies to
real fixes. Here there is no product change to prove: a test asserting
"heap instance deleted on close()" would fail on current code only because
no current caller creates a heap instance — it would test a non-existent
API contract and pass only after the harmful `WA_DeleteOnClose` change the
scout and this review both reject. The existing `LadspaPortDialogTest`
already covers the dialog's stack-lifetime behaviour and passed this
session (see commands below). No test was added or edited.

## Commands and EXIT codes (this session)

- `cmake --build build --target LadspaPortDialogTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-213.r1/logs/build-1.log 2>&1; echo EXIT=$?` → `EXIT=0`
- `ctest -R LadspaPortDialogTest --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-213.r1/logs/test-1.log 2>&1; echo EXIT=$?` (run from `build/tests`) → `EXIT=0`; log tail: `1/1 Test #539: LadspaPortDialogTest ............. Passed    1.06 sec`, `100% tests passed out of 1`.
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-213 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-213.r1/logs/feature-check-1.log 2>&1; echo EXIT=$?` → `EXIT=0`; all 8 gates PASS (base `c0482f9ec`, 0 changed files).

## Self-check

- Decision with evidence: FALSE-POSITIVE, cited above with file:line from
  this session's reads plus two fff greps (0 heap callers).
- Regression test: not applicable for a FALSE-POSITIVE with no product
  change (see above); existing `LadspaPortDialogTest` passed, EXIT=0.
- Completeness / siblings: all callers checked (`showPorts` definition,
  connect, both test allocations); no other entry point to the dialog.
- Collateral damage: zero files changed; saved data, realtime path and
  undo untouched (dialog is a read-only GUI port display, off the audio
  thread).
- Registration: no new product file, no changed inherited file; gates
  `fork-sources` / `all-sources-reproduce` PASS.
- `git status` clean after commit; no control commands added.

## Other findings

- The constructor calls `show()` at
  `plugins/LadspaBrowser/LadspaPortDialog.cpp:192` and the caller then
  calls `exec()` at `plugins/LadspaBrowser/LadspaBrowser.cpp:188`. This is
  a quirk, not the reported leak, and is out of scope for this cluster;
  noted only because it is the reason a `WA_DeleteOnClose` would misfire.
