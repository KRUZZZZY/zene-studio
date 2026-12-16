FIXED

# Cluster new-p10-228: LOMM reports one fewer control than it has

## Verdict

FIXED (`plugins/LOMM/LOMMControls.h:49-54`). `LOMMControls::controlCount()` returned `49` while the class owns 50
control models: 39 `FloatModel` and 11 `BoolModel` members, `m_lowSideUpwardSuppressModel` declared last
(`plugins/LOMM/LOMMControls.h:76-125`). All 50 are constructed with the controls object as QObject parent
(`plugins/LOMM/LOMMControls.cpp:34-94`), are saved and loaded (`plugins/LOMM/LOMMControls.cpp:162-214` and
`:219-271`), and are reset by the plugin's Init button (`plugins/LOMM/LOMMControls.cpp:97-158`). The reported count is
now `50`, and the header comment records the split so the next model edit has the number in view.

The defect arrived with the plugin import (`git show 89c98a77a5:plugins/LOMM/LOMMControls.h` has `return 49;` with the
same 50 members), so it is not a fork refactor regression.

## What the wrong count can hit

`controlCount()` is a public API (`include/EffectControls.h:59`). Callers in this tree:

- `src/gui/EffectView.cpp:120` uses it only as a visibility predicate (`> 0`), so the app's visible behaviour does not
  change with 49 vs 50; the published count itself was wrong.
- The enumerating surfaces do not use it: controller mapping walks the device's models
  (`src/core/ControlDeviceSupport.cpp:336`) and the agent/structural surface walks them too
  (`src/core/ControlStructuralSupport.cpp:503`), both with `findChildren<AutomatableModel*>`.
- `plugins/LOMM/LOMM.cpp` and `plugins/LOMM/LOMMControlDialog.cpp` never call it (fff grep `controlCount` over
  `plugins/LOMM/` returns only the declaration at `LOMMControls.h:49`).

So the finding's "when" clause is a contract statement, not a live in-tree enumerator: a caller that trusts the count
and walks 49 controls stops one short of the last control. The count is still wrong and is the documented contract of
the virtual. Same defect class and same fix shape as the accepted new-p12-89 (GranularPitchShifter reported 4 of 15).

## Test matrix

| Path | Case | Where |
|---|---|---|
| Normal | the 50 declared models exist and the count reports 50 | `LommSampleRateTest::theReportedCountCoversEveryControlModel` |
| Failure (the finding) | enumerating `controlCount()` controls reaches the last declared control (`m_lowSideUpwardSuppressModel`, display name `Suppress upward compression for side band`) | `LommSampleRateTest::theLastControlModelIsInsideTheReportedCount` |
| Exhaustion | not applicable: no resource, pool or limit is involved; the control set is fixed members |
| Reconfiguration | the models are rebuilt per `LOMMControls` instance, so the test constructs a fresh controls object each slot; no project reload path reads the count |
| Audio thread | nothing added to `processImpl()`/`playImpl`; `controlCount()` has one GUI reader (`EffectView.cpp:120`) and the change is a returned integer, no allocation, lock, wait, I/O or signal |
| Platform | Qt 5.15/MSVC/macOS: no Qt-6-only API added; the test uses `findChildren`, `QList` and `displayName()` (all Qt 5), and `static_cast<int>` around `size()` whose type is `int` in Qt 5 and `qsizetype` in Qt 6 |

Regression file: `tests/src/plugins/LommSampleRateTest.cpp` (the existing LOMM test file; its target compiles the real
LOMM sources, so the test drives the production class, not a stub).

## RED / GREEN evidence

RED before the product change (current tree, `controlCount()` = 49). `Totals: 6 passed, 2 failed, 0 skipped`:

```
FAIL!  : LommSampleRateTest::theReportedCountCoversEveryControlModel() Compared values are not the same
   Actual   (controls.controlCount())        : 49
   Expected (static_cast<int>(models.size())): 50
FAIL!  : LommSampleRateTest::theLastControlModelIsInsideTheReportedCount() 'lastControl < controls.controlCount()' returned FALSE. (enumerating 49 controls stops before control 49 (Suppress upward compression for side band))
```

GREEN after the fix: `100% tests passed out of 1`, exit `0`.

Reverse-patch proof (product file only, tests untouched): patch reversed, rebuilt, test FAILS (exit `8`); patch
reapplied, rebuilt, test PASSES (exit `0`), same two assertions as the RED run above.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-228.r1/logs`.

| Step | Exact command | Exit | Log |
|---|---|---:|---|
| build RED | `cmake --build build --target LommSampleRateTest -j4 > .../logs/build-1-red.log 2>&1` | 0 | `build-1-red.log` (`Built target LommSampleRateTest`) |
| test RED | `cd build/tests && ctest -R '^LommSampleRateTest$' --output-on-failure > .../logs/test-1-red.log 2>&1; echo EXIT=$? >> .../test-1-red.log` | 8 | `test-1-red.log` |
| build GREEN | `cmake --build build --target lomm LommSampleRateTest -j4 > .../logs/build-2-green.log 2>&1; echo EXIT=$? >> .../build-2-green.log` | 0 | `build-2-green.log` |
| test GREEN | `cd build/tests && ctest -R '^LommSampleRateTest$' --output-on-failure > .../logs/test-2-green.log 2>&1; echo EXIT=$? >> .../test-2-green.log` | 0 | `test-2-green.log` (`100% tests passed out of 1`) |
| reverse product patch | `git diff -- plugins/LOMM/LOMMControls.h > .../logs/fix.patch && git apply -R .../logs/fix.patch; echo EXIT=$?` | 0 | `fix.patch` (one hunk: `return 49;` restored) |
| build RED proof | `cmake --build build --target lomm LommSampleRateTest -j4 > .../logs/build-3-red-proof.log 2>&1; echo EXIT=$? >> .../build-3-red-proof.log` | 0 | `build-3-red-proof.log` |
| test RED proof | `cd build/tests && ctest -R '^LommSampleRateTest$' --output-on-failure > .../logs/test-3-red-proof.log 2>&1; echo EXIT=$? >> .../test-3-red-proof.log` | 8 | `test-3-red-proof.log` |
| restore product patch | `git apply .../logs/fix.patch; echo EXIT=$?` | 0 | header back to `return 50;` |
| build GREEN proof | `cmake --build build --target lomm LommSampleRateTest -j4 > .../logs/build-4-green-proof.log 2>&1; echo EXIT=$? >> .../build-4-green-proof.log` | 0 | `build-4-green-proof.log` |
| test GREEN proof | `cd build/tests && ctest -R '^LommSampleRateTest$' --output-on-failure > .../logs/test-4-green-proof.log 2>&1; echo EXIT=$? >> .../test-4-green-proof.log` | 0 | `test-4-green-proof.log` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-228 > .../logs/gates-1.log 2>&1; echo EXIT=$? >> .../logs/gates-1.log` | 0 | `gates-1.log`, `RESULT: PASS` (all 8 rows PASS) |

`...` above is always `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-228.r1/logs`.

Rebuilt targets: `lomm` (the shared plugin module) and `LommSampleRateTest`. fff `LOMMControls.h` shows those are the
only targets that include the changed header (`plugins/LOMM/CMakeLists.txt:3`, `tests/CMakeLists.txt:5542`); `zene`
does not include it and was not rebuilt.

The CTest family for this area is one test: `ctest -N -R 'Lomm|LOMM'` lists `Test #863: LommSampleRateTest` only, and
`test-4-green-proof.log` is that test passing after the final rebuild (no stale binary: the build immediately precedes
the run).

## Files in the commit

- `plugins/LOMM/LOMMControls.h` - `controlCount()` returns 50 with the model split recorded.
- `tests/src/plugins/LommSampleRateTest.cpp` - two regression slots and their helpers.
- `tests/upstream-modifications.txt` - registration for the changed inherited header.
- `docs/qwen-fixes-2026-10/cluster-new-p10-228.md` - this report.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
   `git diff -- plugins/LOMM/LOMMControls.h > logs/fix.patch && git apply -R logs/fix.patch` (exit `0`), rebuild
   (exit `0`), `ctest -R '^LommSampleRateTest$'` -> exit `8`, `Totals: 6 passed, 2 failed`, both new slots fail
   (`test-3-red-proof.log`). Restored: `git apply logs/fix.patch` (exit `0`), rebuild (exit `0`), same ctest -> exit
   `0`, `100% tests passed out of 1` (`test-4-green-proof.log`). The first RED run before the fix was the same
   failure (`test-1-red.log`, exit `8`).
2. **The test is deterministic.** No clock, sleep, thread or engine signal change: each slot constructs a
   `lmms::LOMMControls controls(nullptr)` (models are built in the constructor) and reads
   `findChildren<AutomatableModel*>(QString(), Qt::FindDirectChildrenOnly)` plus `controlCount()`. The only seam is
   the QObject child list, which QObject fills in construction order; the second slot finds the last control by its
   display name rather than by index, so member reordering cannot make it flaky.
3. **The fix is at the cause and complete.** The cause is the literal 49 in `controlCount()`; it now returns 50 and the
   comment names the 39+11 split. Readers checked: only `src/gui/EffectView.cpp:120` (`> 0`) reads it; the enumerating
   paths (`src/core/ControlDeviceSupport.cpp:336`, `src/core/ControlStructuralSupport.cpp:503`) do not use it and stay
   consistent; LOMM's own `saveSettings`/`loadSettings`/`resetAllParameters` already cover
   `m_lowSideUpwardSuppressModel` (`plugins/LOMM/LOMMControls.cpp:86`, `:162-214`, `:219-271`), so 50 is the true
   count. Siblings checked: the other LOMM file that could rely on the count (`LOMMControlDialog.cpp`) never calls it
   (fff grep). No command or control id changed, so no `ControlCommandsSnapshot` canary is touched.
4. **No collateral damage.** The save/load schema is untouched (`depth` ... `lowSideUpwardSuppress` tags and order
   unchanged, `plugins/LOMM/LOMMControls.cpp:162-271`), so old projects load exactly as before. No limit or check was
   added, so nothing can reject a caller that exceeds a bound. The only behaviour change is the returned integer.
5. **ALREADY-FIXED/FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, and the pre-fix code is cited above
   (`plugins/LOMM/LOMMControls.h:49-54`, `return 49;` at `git show 8e48d6bd35:plugins/LOMM/LOMMControls.h`, the branch's
   base commit) with the 50 members at `LOMMControls.h:76-125`.

## Other findings

- `tests/reference/LOMM/LOMMControls.h` is a frozen verbatim upstream copy (blob-pinned in `tests/reference/ORIGIN.tsv`)
  and still says `return 49;`. It is not built and was deliberately not edited.
- Not audited here: whether other plugins' literal `controlCount()` values match their model members. That is outside
  this finding's scope; new-p12-89 already corrected the GranularPitchShifter one.
