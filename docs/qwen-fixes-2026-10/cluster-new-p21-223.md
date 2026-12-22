ALREADY-FIXED

# cluster new-p21-223 — LinkedModelGroup destroyed handler accesses the model during destruction

Finding: `src/core/LinkedModelGroups.cpp` (historical line 83). The `Qt::DirectConnection`
`destroyed` lambda called `model->objectName()` after destruction had begun.

## Decision: ALREADY-FIXED on this branch

The fix landed earlier as commit `fce84f81f3` ("fix(linked-models): erase a destroyed
model's entry under its registered name (cluster new-p15-99)"), confirmed an ancestor
of HEAD `be86a89e2f` (`git merge-base --is-ancestor fce84f81f3 HEAD`, EXIT=0). Current
code at HEAD:

- `src/core/LinkedModelGroups.cpp:92` — the registration key is captured by value at
  `addModel` time: `const std::string key(name.toUtf8().data())`, stored in the map at
  `:93` (`m_models.emplace(key, ModelInfo(name, model))`).
- `src/core/LinkedModelGroups.cpp:94-98` — the destroyed lambda no longer reads the
  dying model: `[this, model, key](jo_id_t){ eraseRegisteredModel(key, model); }` under
  `Qt::DirectConnection`. Both `key` and `model` are copies captured at connect time.
- `src/core/LinkedModelGroups.cpp:116-123` — `eraseRegisteredModel` identity-checks the
  entry (`itr->second.m_model != model`) and erases by the captured key; it performs no
  `objectName()` or member dereference of the dying model. The only use of the pointer
  is identity comparison and the `modelRemoved(model)` emission at `:121`.
- `include/LinkedModelGroups.h:133-136` — the helper is declared with the rationale that
  a destroyed-after-replacement model must not erase the replacement's entry.
- `src/core/LinkedModelGroups.cpp:85-89` — a second model under a taken name is refused
  before `connect()`, so a refused duplicate's destruction cannot erase the owner's
  entry (cluster new-p9-224).

Pre-fix code (`git show fce84f81f3^:src/core/LinkedModelGroups.cpp`, the `addModel`
destroyed lambda) called `getModel(model->objectName().toStdString())`,
`emit modelRemoved(model)` and `eraseModel(model->objectName())` — re-reading the
mutable `objectName` of the model being destroyed, exactly as the finding describes.
The regression it caused (renamed model leaves a dangling entry) is documented in
`docs/qwen-fixes-2026-10/cluster-new-p15-99.md`.

### Siblings checked (no change needed)

- `src/core/LinkedModelGroups.cpp:108-111` — `removeControl` still keys by
  `mdl->objectName().toStdString()`. Safe: every caller passes a live model (e.g.
  `src/gui/LinkedModelGroupViews.cpp` remove button calls it before `delete`), and the
  identity guard in `eraseRegisteredModel` prevents a second `modelRemoved` on later
  destruction. It is rename-sensitive (a renamed model is not found by this path) but
  that is the pre-existing contract, unchanged by the destroyed-handler fix; fixing it
  would require a key lookup by pointer identity, which is out of this finding's scope
  and would change behaviour for live callers.
- `src/core/LinkedModelGroups.cpp:121` — `emit modelRemoved(model)` still passes the
  pointer whose destruction has begun. No subscriber exists in `src/` today (fff grep
  `modelRemoved` in `src/ include/`: only the declaration
  `include/LinkedModelGroups.h:115`, the emission at `:121`, and test subscribers at
  `tests/src/core/AutomatableModelTest.cpp:246,265,285` and
  `tests/src/core/LinkedModelGroupsTest.cpp:63`). The `QObject` base is alive during
  `~QObject::destroyed` emission, and any future handler must treat the pointer as
  identity-only. Pre-existing contract; not changed here.
- `git diff fce84f81f3 HEAD -- src/core/LinkedModelGroups.cpp include/LinkedModelGroups.h`
  is empty (EXIT=0): nothing on this fix base regressed the captured-key handler. (The
  sibling `new-p9-227` fix `ee59918c6d` for `clearModels()`/`eraseModel()` announcement
  is not an ancestor of this HEAD and is a different finding, out of scope here.)

## Regression evidence

The deterministic regression already exists: `tests/src/core/LinkedModelGroupsTest.cpp:204-218`
`renamedModelIsErasedUnderRegisteredName` — `addModel(model,"x")`, rename to `"y"`,
synchronously `delete`, assert `modelRemoved` fired once and `modelNum()==0`. On the
pre-fix code the renamed lookup misses, the removed count is 0 and the group keeps a
dangling entry. Procedure step 4b was executed against the historical fix patch
(`git diff fce84f81f3^ fce84f81f3 -- src/core/LinkedModelGroups.cpp
include/LinkedModelGroups.h`):

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-223.r1/logs`.

| step | command | exit | log |
|---|---|---|---|
| build | `cmake --build build --target LinkedModelGroupsTest -j4` | 0 | `build-1.log` |
| green (current HEAD) | `cd build/tests && ctest -R LinkedModelGroupsTest --output-on-failure` | 0 | `test-1.log` |
| 4b patch | `git diff fce84f81f3^ fce84f81f3 -- src/core/LinkedModelGroups.cpp include/LinkedModelGroups.h > <logs>/fix.patch` | 0 | `fix.patch` (67 lines) |
| 4b reverse | `git apply -R <logs>/fix.patch` | 0 | — |
| 4b build | `cmake --build build --target LinkedModelGroupsTest -j4` | 0 | `build-4b-unfixed.log` |
| **4b RED** | `cd build/tests && ctest -R '^LinkedModelGroupsTest$' --output-on-failure` | **8** (`renamedModelIsErasedUnderRegisteredName` FAIL: `Actual (log.removed.size()): 0`, `tests/src/core/LinkedModelGroupsTest.cpp(216)`) | `test-4b-unfixed.log` |
| 4b re-apply | `git apply <logs>/fix.patch` | 0 | — |
| 4b build | `cmake --build build --target LinkedModelGroupsTest AutomatableModelTest -j4` | 0 | `build-4b-fixed.log` |
| **4b GREEN** | `cd build/tests && ctest -R 'LinkedModelGroupsTest\|AutomatableModelTest' --output-on-failure` | **0** (2/2) | `test-4b-fixed.log` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** (all PASS) | `feature-check-1.log` |
| pre-check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-223` | 1 (before report/commit existed) | `submit-check-pre.log` |

After 4b re-apply, `git status --porcelain` is clean (EXIT=0): the worktree is identical
to HEAD, and only this report is added. No product file is changed by this job.

## Self-check

1. **Regression test FAILS with the product change reverted, PASSES with it.** Measured
   both ways (see table): with the `fce84f81f3` product hunks reverse-applied
   (`git apply -R fix.patch`, EXIT=0) and rebuilt (`build-4b-unfixed.log`, EXIT=0),
   `ctest -R '^LinkedModelGroupsTest$'` exits **8** with
   `renamedModelIsErasedUnderRegisteredName` failing on
   `Actual (log.removed.size()): 0` (`test-4b-unfixed.log`); with the patch restored
   (`git apply fix.patch`, EXIT=0) and rebuilt (`build-4b-fixed.log`, EXIT=0), the same
   family exits **0** (`test-4b-fixed.log`, 2/2 with `AutomatableModelTest`). On current
   unmodified HEAD the test passes (`test-1.log`, EXIT=0) — the already-fixed proof.
   Verdict note: for an ALREADY-FIXED claim this is the correct form of the 4b proof —
   the test catches the original defect; there is no new product change to revert.
2. **Deterministic.** `tests/src/core/LinkedModelGroupsTest.cpp:204-218` is fully
   synchronous: `addModel`, `setObjectName("y")`, `delete`, then assertions on a
   `QList` recording `modelRemoved` emissions (`:57-66`). No wall-clock, no sleeps, no
   threads, no `QTest::qWait`. The seam is the synchronous `Qt::DirectConnection`
   destroyed-handler itself.
3. **Fix at the cause and complete.** No product code was changed by this job; the cause
   (re-reading `objectName()` during destruction) was removed by `fce84f81f3`. Every
   caller/sibling was checked (see Siblings): the destroyed path (`:92-98`, captured
   key + identity guard), `removeControl` (`:108-111`, live model, identity-guarded),
   the duplicate refusal (`:85-89`), and the `modelRemoved(model)` emission (`:121`, no
   `src/` subscriber — verified by fff grep this session). `removeControl`'s live
   `objectName` lookup was deliberately not touched: it is not a destruction path, and
   changing it would alter live-caller behaviour beyond this finding.
4. **No collateral damage.** This job changes no product code, no saved data, no limits
   and no registration — only this report. Save/load paths in
   `src/core/LinkedModelGroups.cpp:57-75` are untouched and identical to HEAD
   (`git diff fce84f81f3 HEAD` on both product files is empty). `feature_check.py` exits
   0 with all gates PASS (`feature-check-1.log`). Realtime/undo/commands: nothing added
   anywhere; `addModel`'s only product caller is plugin setup, not an audio path.
5. **ALREADY-FIXED evidence.** `src/core/LinkedModelGroups.cpp:92` (key captured by
   value), `:94-98` (lambda captures `key`, reads no model state), `:116-123`
   (identity-checked erase by captured key, no `objectName()` dereference);
   `include/LinkedModelGroups.h:133-136` (helper contract);
   `git show fce84f81f3^:src/core/LinkedModelGroups.cpp` (pre-fix lambda re-read
   `model->objectName()` three times); `git merge-base --is-ancestor fce84f81f3 HEAD`
   EXIT=0. The 4b RED/GREEN run above proves the existing regression test distinguishes
   the two states.
6. **`submit_check.py` result:** run after the commit; output recorded in
   `submit-check-final.log` in the log folder (pre-commit run: `submit-check-pre.log`,
   EXIT=1 with the expected missing-report/missing-commit failures only).

## Other findings (not fixed here, out of scope)

- `src/core/LinkedModelGroups.cpp:108-111` — `removeControl` keys by the live model's
  current `objectName`; a renamed model is not found by this path. Pre-existing
  contract, not a destruction-time access; a pointer-identity lookup would be a
  separate change (and is partly covered by the not-on-this-base `new-p9-227` lane for
  the `eraseModel`/`clearModels` siblings).
- `src/core/LinkedModelGroups.cpp:121` — `emit modelRemoved(model)` passes the dying
  pointer. Safe today only because nothing in `src/` subscribes; future subscribers
  must treat it as identity-only.
