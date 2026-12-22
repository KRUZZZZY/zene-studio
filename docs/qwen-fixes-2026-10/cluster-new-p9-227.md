FIXED

# cluster new-p9-227 — Clearing a model group leaves views holding stale model pointers

Finding: `src/core/LinkedModelGroups.cpp` (historical line 123). `clearModels()` cleared the
model map without emitting `modelRemoved`; a later model destruction is not reported either,
because the map no longer holds the models.

## Decision: REAL — the silent removal is a real defect; the view crash as described is not reachable in this tree

Code at the branch tip before this change:

- `src/core/LinkedModelGroups.cpp:136-139` (before): `clearModels()` was `m_models.clear();`.
  It dropped every registration and emitted nothing, while the third removal path,
  `eraseRegisteredModel` (`src/core/LinkedModelGroups.cpp:116-126`, `emit modelRemoved` at `:124`),
  does announce. The class declares `modelAdded`/`modelRemoved` for exactly that
  (`include/LinkedModelGroups.h:115`), so `clearModels()` broke the group's own contract.
- `src/core/LinkedModelGroups.cpp:128-131` (before): the by-name sibling `eraseModel()` was
  `m_models.erase(name.toStdString()) > 0` — the same silent drop, on the second removal path.
- After such a silent removal the entries are gone, so the destroyed-model callback installed by
  `addModel` (`src/core/LinkedModelGroups.cpp:92-96`) reaches `eraseRegisteredModel`, finds no
  entry for the model, and returns without a signal (`:121-122`). That is the mechanism the
  finding describes: the removal is never reported, not even at destruction.
- Reachability of the described view crash. No product code connects to
  `LinkedModelGroup::modelRemoved`; the only subscribers are tests
  (`tests/src/core/AutomatableModelTest.cpp:246,265,285`,
  `tests/src/core/LinkedModelGroupsTest.cpp:63`). And no product code calls `clearModels()`:
  `include/LinkedModelGroups.h:130` declares it, `src/core/LinkedModelGroups.cpp:144` defines it,
  nothing else mentions it (parenthetical hit in `docs/qwen-fixes-2026-10/cluster-new-p9-224.md:25`).
  So "clear a group while its view exists" cannot be driven in this tree today, and no view is
  actually holding a freed pointer because of a clear. The defect is latent — it is fixed at the
  cause so it cannot bite when a caller or a subscriber appears, and so all three removal paths
  agree with the signal contract.

## Fix

- `src/core/LinkedModelGroups.cpp:144-156`: `clearModels()` snapshots the `(key, model)` pairs and
  calls `eraseRegisteredModel` for each one, so every removal is announced before its entry goes.
  The snapshot makes the call re-entrancy safe: a listener may register or remove models while the
  announcements run without invalidating the iteration, and the models it registers survive the
  clear (the clear drops what was registered when it was called, and it always terminates).
- `src/core/LinkedModelGroups.cpp:131-139`: `eraseModel(name)` — the sibling by-name removal — now
  routes through the same helper, so it announces too. Its return value is unchanged (`true` when
  an entry was erased, `false` and no signal for a name the group does not hold).
- No header change: the helper already exists (`include/LinkedModelGroups.h:133-136`), no
  declaration changed, so no include-cascade rebuild. `src/core/LinkedModelGroups.cpp` is recorded
  in `tests/upstream-modifications.txt`; no new file exists, so `tests/fork-sources.txt` is
  untouched. No control command was added; `commands_snapshot.json` is untouched.

## Test matrix

| path | test (`tests/src/core/LinkedModelGroupsTest.cpp`) | expectation |
|---|---|---|
| normal | `clearModelsAnnouncesEveryRegisteredModel` (`:233`) | one `modelRemoved` per model in map order, `modelNum()==0`, `containsModel()` false; later destruction and a second clear announce nothing more |
| exhaustion | `clearModelsAnnouncesManyModelsOnce` (`:269`) | 64 models, one clear: 64 announcements, none twice; destroying them afterwards adds none |
| failure | `eraseModelAnnouncesRemoval` (`:294`) | `eraseModel("x")` announces once and returns true; `eraseModel("x")` again returns false and announces nothing; deleting the model adds nothing |
| reconfiguration | `modelRegisteredDuringClearSurvives` (`:319`) | a listener that registers a model during the announcements keeps its entry (`modelNum()==1`), the clear terminates, and the late model announces its own removal when it is destroyed |
| audio thread | no test — see Self-check | `clearModels`/`eraseModel` have no caller; the only `addModel` caller is `Lv2Proc::createPorts` (`src/core/lv2/Lv2Proc.cpp:1044`), main thread |
| platform | same tests on the Qt 5/Qt 6 build | only `<utility>`/`<vector>` and structured bindings; no Qt-6-only API, no platform code |

The tests are synchronous: a `RemovalLog` (`tests/src/core/LinkedModelGroupsTest.cpp:57-67`)
connects to the signal and records the emissions in order. No threads, timers, sleeps or clock.

## Commands and exit codes (copied from the logs in the run's log folder)

| step | command | exit | log |
|---|---|---|---|
| RED build | `CCACHE_TEMPDIR=<logs>/ccache-tmp cmake --build build --target LinkedModelGroupsTest -j4` | 0 | `build-red-1.log` |
| **RED** | `cd build/tests && ctest -R '^LinkedModelGroupsTest$' --output-on-failure` | **8** (9 passed, 4 failed: the four new cases, `Actual 0` announcements) | `test-red-1.log` |
| GREEN build | `... cmake --build build --target zene LinkedModelGroupsTest AutomatableModelTest LinkedModelGroupViewLifetimeTest Lv2StateTest Lv2ViewBaseLifetimeTest ControlDeviceCatalogueTest -j4` | 0 | `build-green-1.log` |
| **GREEN** | `cd build/tests && ctest -R '^LinkedModelGroupsTest$' --output-on-failure` | **0** | `test-green-1.log` |
| family | `cd build/tests && ctest -R '^(LinkedModelGroupsTest\|AutomatableModelTest\|LinkedModelGroupViewLifetimeTest\|Lv2StateTest\|Lv2ViewBaseLifetimeTest\|ControlDeviceCatalogueTest\|Lv2InstrumentKeyRegressionTest)$' --output-on-failure` | **0** (7/7) | `test-family-1.log` |
| 4b patch | `git diff -- src/core/LinkedModelGroups.cpp > <logs>/fix.patch` | 0 | `fix.patch` (46 lines) |
| 4b reverse | `git apply -R <logs>/fix.patch` | 0 | — |
| 4b build | `... cmake --build build --target zene LinkedModelGroupsTest -j4` | 0 | `build-4b-unfixed.log` |
| **4b RED** | `cd build/tests && ctest -R '^LinkedModelGroupsTest$' --output-on-failure` | **8** (same 4 cases, `Actual 0`) | `test-4b-unfixed.log` |
| 4b re-apply | `git apply <logs>/fix.patch` | 0 | — |
| 4b build | `... cmake --build build --target zene LinkedModelGroupsTest -j4` | 0 | `build-4b-fixed.log` |
| **4b GREEN** | `cd build/tests && ctest -R '^LinkedModelGroupsTest$' --output-on-failure` | **0** | `test-4b-fixed.log` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** (all PASS; complexity and file-length "no new item in your files") | `feature-check-2.log` |
| check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p9-227` | see the Self-check section | `submit-check-1.log` |

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-227.r1/logs`.

## Self-check

1. **Regression test fails without the product change, passes with it.** Measured both ways.
   With `src/core/LinkedModelGroups.cpp` reverted (`git apply -R fix.patch`, exit 0) and rebuilt
   (`build-4b-unfixed.log`, exit 0), `ctest -R '^LinkedModelGroupsTest$'` exits **8** with
   `clearModelsAnnouncesEveryRegisteredModel`, `clearModelsAnnouncesManyModelsOnce`,
   `eraseModelAnnouncesRemoval` and `modelRegisteredDuringClearSurvives` failing on
   `Actual (log.removed.size()): 0` (`test-4b-unfixed.log`). With the patch restored
   (`git apply fix.patch`, exit 0) and rebuilt (`build-4b-fixed.log`, exit 0), the same command
   exits **0** (`test-4b-fixed.log`). The pre-fix RED run is `test-red-1.log`, exit 8.
2. **Deterministic.** The tests use a synchronous `QObject::connect` on the group's
   `modelRemoved` signal and a `QList` of pointers; no wall-clock, no `QTest::qWait`, no threads,
   no audio engine beyond the suite's existing `Engine::init(true)` in `initTestCase`. Order
   assertions are on the `std::map` key order ("a","b","c"), not on timing.
3. **Fix at the cause and complete.** The cause is "a removal that does not go through
   `eraseRegisteredModel`". All three removal paths now do: the destroyed-model callback
   (`addModel`, `:92-96`), `removeControl` (`:108-111`) and — new — `eraseModel` (`:131-139`) and
   `clearModels` (`:144-156`). Every caller was checked: `clearModels` and `eraseModel` have no
   caller in `src/`, `include/`, `plugins/` or `tests/` (only the declaration
   `include/LinkedModelGroups.h:127,130` and the definitions); `addModel`'s only product caller is
   `src/core/lv2/Lv2Proc.cpp:1044` (`createPorts`, setup, main thread); the view's `addControl`
   caller passes `removable=false` (`src/gui/Lv2ViewBase.cpp:119-123`). No header changed, so no
   include cascade; I still rebuilt `zene` plus the six related test targets and they all pass
   (`test-family-1.log`).
4. **No collateral damage.** `saveValues`/`loadValues` (`src/core/LinkedModelGroups.cpp:57-75`) and
   `linkControls` are untouched; the models, their object names and registration keys are
   unchanged, so save files load and save byte-identically. No limit or check was added, so no
   other caller is rejected. `eraseModel` keeps its return contract (true when an entry was
   erased, false and silent otherwise). The only behaviour change is the new announcement on the
   two paths that used to be silent, and nothing in product code subscribes to it.
   Realtime/undo/commands: neither function is on an audio path (no caller at all; the one
   `addModel` caller runs at plugin instantiation); no allocation, lock, wait or log was added to
   any process/render function; no undo command, no control command, no snapshot change.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence (n/a, verdict FIXED).** The reachability facts are in
   the Decision section: `src/core/LinkedModelGroups.cpp:116-126` is the only announcing path, no
   product subscriber to `modelRemoved`, no caller of `clearModels()`. The finding's *harm* was
   unreachable; its *code defect* was real and is what this commit fixes.
6. **`submit_check.py` result** (run after the commit, log `submit-check-1.log`): exit **0**,
   `RESULT: PASS - submit`. Rows: `commits on the branch` PASS, `working tree clean` PASS,
   `report docs/qwen-fixes-2026-10/cluster-new-p9-227.md` PASS, `tests added or changed` PASS,
   `gates (feature_check.py)` PASS. Its five ASK items are answered in items 1-5 above.

## Other findings (not fixed here, out of scope)

- `src/gui/LinkedModelGroupViews.cpp:93-107`: the remove button of a linked control calls
  `m_model->removeControl(controlModel)` and then `delete controlModel`, but nothing removes the
  view's own `m_widgets` entry, so the widget would keep a `Control` whose model was deleted (the
  comment "will also remove it from the UI" assumes a `modelRemoved` subscriber that no product
  code installs). It is latent today: the only product caller of `addControl` passes
  `removable=false` (`src/gui/Lv2ViewBase.cpp:119-123`), and `LinkedModelGroupView::removeControl`
  itself has no product caller. A follow-up should either wire the view to `modelRemoved` or call
  the view's `removeControl` from the button.
- `tests/coverage-baseline-all.tsv:681` still records `src/core/LinkedModelGroups.cpp` at 71.67 %;
  the new announcements are covered by `LinkedModelGroupsTest`, but I did not re-measure coverage
  (no coverage target was run for this unit).
