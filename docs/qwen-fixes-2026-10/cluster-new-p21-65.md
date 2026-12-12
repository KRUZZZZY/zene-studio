FALSE-POSITIVE

# cluster new-p21-65 — `setPlaylist` truncates fractional scene indices

Verdict: **FALSE-POSITIVE**. `session.set_playlist` with `scenes: [1.5]` is refused with
`InvalidArgs` and writes no follow chain on any scene. It does not become scene 1, and no
product file was changed to reach that result.

## The finding

`src/core/ControlCommandsSessionPerform.cpp:161` (historical line), claim: "the `scenes` array is
untyped, and each value is converted with `toInt(-1)`, so `1.5` silently becomes scene 1 instead of
being rejected."

## Evidence

### 1. The product code already refuses it, one line later

`src/core/ControlCommandsSessionPerform.cpp:161-164` (this branch, unmodified):

```cpp
for (const QJsonValue& value : args.value(QStringLiteral("scenes")).toArray())
{
    const int scene = value.toInt(-1);
    if (scene < 0 || scene >= model->sceneCount()) { return ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("scene %1 is not in the grid").arg(scene)); }
```

`QJsonValue::toInt(defaultValue)` does not truncate a fraction: for a Double that is not a whole
number it returns *the default*, which here is `-1`, and the range check on the very next line
refuses it. The value never reaches `std::vector<int> scenes` (line 160/170) and never reaches
`model->scene(scenes[i]).setFollowActions(...)` (line 177-179). So no chain is written, and the
refusal happens before `sessionBlockXml` (line 174) and `recordSessionEdit` (line 183): no undo step either.

### 2. That `toInt` rule holds on both supported Qt majors (not Qt-6-only)

- Qt 6.12.0 documentation, `QJsonValue::toInt` (read this session with the Qt docs tool,
  `doc.qt.io/qt-6/qjsonvalue.html`): "Converts the value to an int and returns it. If type() is not
  Double or the value is not a whole number, the defaultValue will be returned."
- Qt 5.15 source, `qtbase/src/corelib/serialization/qjsonvalue.cpp`
  (`raw.githubusercontent.com/qt/qtbase/5.15/src/corelib/serialization/qjsonvalue.cpp`, read this
  session):

  ```cpp
  case QCborValue::Double: {
      const double dbl = toDouble();
      int dblInt;
      convertDoubleTo<int>(dbl, &dblInt);
      return dbl == dblInt ? dblInt : defaultValue;
  }
  ```

  Same rule: `1.5` yields the default (`-1`), never `1`. Qt 5.15.19 is the other Qt on this box
  (`qmake --version`).

### 3. Observed on this branch's own build

A probe test was added to `tests/src/core/SessionPerformTest.cpp` (the probe is *not* committed; its
patch is kept at `logs/probe-test.patch`, sha256 `351f5b9e047e83108941f769e87477efeea7bede0f5906785466668389f4c1b5`).
It asserts the finding's own contract:

| probe | assertion |
| --- | --- |
| `aFractionalSceneIsRefusedNotTruncated` | `scenes: [1.5]` → `errorKind == InvalidArgs`, and every scene's `followActions()` stays empty |
| `aMixedPlaylistWithAFractionWritesNothing` | `scenes: [2, 1.5]` → `InvalidArgs`, no chain written for the good scene either |
| `aWholeDoubleSceneIsAccepted` | a whole-number double (`1.0`) is the normal path, not a refusal |
| `aNonNumericSceneIsRefused` | `[true]` and `["1"]` are refused the same way |

Run against **unmodified** product code (`git diff -- src/ include/ | wc -l` printed `0` while the
probe ran), all four probes and the pre-existing `aPlaylistChainsTheScenes` PASS —
`logs/test-3.log`, EXIT=0, Qt 6.12.0 / GCC 16.2.1:

```
PASS   : SessionPerformTest::aFractionalSceneIsRefusedNotTruncated()
PASS   : SessionPerformTest::aWholeDoubleSceneIsAccepted()
PASS   : SessionPerformTest::aNonNumericSceneIsRefused()
PASS   : SessionPerformTest::aMixedPlaylistWithAFractionWritesNothing()
PASS   : SessionPerformTest::aPlaylistChainsTheScenes()
Totals: 7 passed, 0 failed, 0 skipped, 0 blacklisted, 533ms
```

Transparency about the first probe run (`logs/test-1.log`, EXIT=8): the suite failed there on one
**probe** assertion of mine, `QVERIFY(!run("control.undo").ok)`, which assumed an empty undo history;
the shared `Song` still held steps from earlier test functions, so that assertion was wrong about the
fixture, not about `set_playlist`. In that same run `aFractionalSceneIsRefusedNotTruncated`,
`aWholeDoubleSceneIsAccepted` and `aNonNumericSceneIsRefused` already PASSed
(`test-1.log`), and the fourth function passed its refusal and untouched-grid assertions too and
failed only on the undo-history line, its last statement. I dropped the faulty undo assertion and
reran (`test-2.log`, `test-3.log`, both EXIT=0) rather than keep a test that asserts something
unrelated to the finding.

### 4. No other path converts the value

- Wire path: `src/core/ControlServer.cpp:537` parses the line with `QJsonDocument::fromJson`, and
  line 565 passes the parsed object straight to `m_registry->invoke(...)` — no numeric coercion, so
  the handler sees the client's Double `1.5`.
- Registry: `src/core/ControlRegistry.cpp:255` validates the args schema, then calls the handler.
  `scenes` is registered with `arrayProperty()` (line 300 of the session file), which declares no
  `"items"` type; the per-element refusal therefore has to be (and is) the handler's `toInt(-1)` +
  range check.
- GUI caller: `src/gui/SessionGridMenus.cpp:264-268` sends `QJsonArray{scene, scene + 1}` / `{scene}`
  from `int` scene indices, so a fraction cannot enter from the menu either.
- `setPlaylist` has one registration and one handler; there is no second entry point.

### 5. Family sweep — the sibling checks the finding asks for already exist

- Scalar integers are schema-checked as whole numbers: `src/core/ControlSchema.cpp:49-52`
  (`typeMatches`, `"integer"` → `value.isDouble() && std::floor(value.toDouble()) == value.toDouble()`),
  so `scene`, `track` and `position_ticks` in this command family cannot be fractional.
- The follow-action target, the other integer that flows into a scene index, has exactly the
  explicit guard the finding recommends: `intField()` in
  `src/core/ControlCommandsSessionFollow.cpp:128-150` ("A JSON number is a double, so the value must
  also be a whole number inside the int range").
- The array element path (`scenes`) is the only untyped one, and it is refused by the conversion +
  range check shown in §1, verified in §3.

## Commands run (copied from the logs)

| # | command | log | exit |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target SessionPerformTest -j4` | `logs/build-1.log` | 0 |
| 2 | `cd build/tests && ctest -R "^SessionPerformTest$" --output-on-failure` (probe v1) | `logs/test-1.log` | 8 |
| 3 | `cmake --build build --target SessionPerformTest -j4` (probe v2) | `logs/build-2.log` | 0 |
| 4 | `cd build/tests && ctest -R "^SessionPerformTest$" --output-on-failure` | `logs/test-2.log` | 0 |
| 5 | `cd build/tests && ./SessionPerformTest aFractionalSceneIsRefusedNotTruncated aWholeDoubleSceneIsAccepted aNonNumericSceneIsRefused aMixedPlaylistWithAFractionWritesNothing aPlaylistChainsTheScenes` | `logs/test-3.log` | 0 |
| 6 | `git diff -- src/ include/ \| wc -l` (with the probe in the tree) | printed `0` | 0 |
| 7 | `git checkout -- tests/src/core/SessionPerformTest.cpp` | `git status --porcelain` empty | 0 |
| 8 | `FEATURE_CHECK_LOG_DIR=…/logs/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `logs/gate-1.log` | 0 |

Gate table (`logs/gate-1.log`, 0 changed files at that point):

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

## Why this is not "hardened" anyway

Adding an explicit `std::floor` check in `setPlaylist` would leave observable behaviour identical on
Qt 5 and Qt 6 (the fraction is already refused), and the test for it would pass against the
unmodified product code — the wrong-test case that procedure step 4b rejects. It would also mean
touching a command handler for a fix whose only visible delta is the error text, which the job's
scope rules exclude. The text issue is recorded under Other findings instead of changed.

## Self-check

1. *"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."*
   Not applicable: the verdict is FALSE-POSITIVE, so there is no product change and no regression
   test. The probe run is the evidence: it PASSES against unmodified code (`logs/test-3.log`, EXIT=0;
   `git diff -- src/ include/` was empty, §3). `git status --porcelain` is empty after the probe was
   reverted (`EXIT=0`).
2. *"The test is deterministic: no wall-clock timing, sleeps or races."* The probe calls
   `ControlRegistry::instance()->invoke(...)` with fixed JSON arguments and reads the model directly;
   no sleeps, no threads, no timing. It runs from `build/tests` via ctest and by name, both EXIT=0
   (`logs/test-2.log`, `logs/test-3.log`).
3. *"The fix is at the cause and complete: every caller and sibling was checked."* There is no fix.
   For the sweep: schema whole-number typing (`ControlSchema.cpp:49-52`), the follow-action
   `intField` guard (`ControlCommandsSessionFollow.cpp:128-150`), the playlist handler’s own
   conversion + range check (`ControlCommandsSessionPerform.cpp:163-164`), the single wire entry
   point (`ControlServer.cpp:537,565`) and the single GUI caller (`SessionGridMenus.cpp:264-268`)
   were each read this session; none of them truncates a fraction.
4. *"No collateral damage."* No product, test or registration file changed: the only added file is
   this report. Old projects and saved data are untouched; `feature_check.py` reports 0 changed
   product files and all gates PASS (`logs/gate-1.log`, EXIT=0).
5. *"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
   contract that shows it."* `src/core/ControlCommandsSessionPerform.cpp:163-164` (the `toInt(-1)`
   conversion and the range check that refuses `-1`), backed by the Qt contract
   (`doc.qt.io/qt-6/qjsonvalue.html`, `toInt`; Qt 5.15
   `qtbase/src/corelib/serialization/qjsonvalue.cpp`) and the observed probe run (§3).

## Other findings

- `session.set_playlist` tells a client that sent `1.5` that "scene -1 is not in the grid": the
  message names the substituted default, not the value the client sent
  (`ControlCommandsSessionPerform.cpp:163-164`). Cosmetic; left alone here.
- `arrayProperty()` (`include/ControlVocabulary.h`) declares no `"items"` schema although
  `ControlSchema.cpp:114-127` already validates array items when one is declared. Today every array
  argument in this family checks its elements in the handler, so there is no defect; a future array
  argument would inherit the gap. Not changed here (out of scope).
