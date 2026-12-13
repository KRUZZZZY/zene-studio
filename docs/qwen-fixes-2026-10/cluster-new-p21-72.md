FALSE-POSITIVE

# Cluster new-p21-72: columnsOf "silently truncates fractional track ids"

Finding (Luna patrol, `src/core/ControlCommandsSubScenes.cpp:69`): the `tracks` array of
`session.subscene_create` has no element schema, and `value.toInt(-1)` is said to accept `1.5` as
column 1, so a fractional track id would be silently truncated to a whole column.

It is not. `QJsonValue::toInt` returns its default value — here `-1` — when the number is not a
whole number, and the statement immediately below rejects `-1` with `InvalidArgs`. A fractional
column is refused, not truncated. Verdict on branch `bugs/qwen-new-p21-72` (base `34b5e30a2`):
**FALSE-POSITIVE**. No product code changed.

The finding's path is abbreviated: the file on this branch is
`src/core/ControlCommandsSessionSubScenes.cpp`. Its line 69 is exactly the flagged statement, so
the report is about the right code.

## Evidence (file:line on this branch)

1. **The flagged statement**: `src/core/ControlCommandsSessionSubScenes.cpp:69`
   `const int track = value.toInt(-1);`
2. **The refusal is two lines below**: `:70-74`
   `if (track < 0 || track >= model.trackCount()) { *error = invalid("column %1 is outside the grid's %2 tracks"...); return {}; }`
   A non-whole number becomes `-1`, so `track < 0` fires: `InvalidArgs`, no column appended.
3. **The contract is Qt's, on both supported lines**: `QJsonValue::toInt(int defaultValue)`
   "Converts the value to an int and returns it. If `type()` is not Double or **the value is not a
   whole number**, the `defaultValue` will be returned." — https://doc.qt.io/qt-6/qjsonvalue.html#toInt
   (read: Qt 6.12.0) and https://doc.qt.io/qt-5/qjsonvalue.html#toInt (read: Qt 5.15.18, "introduced
   in Qt 5.2"). So this holds on the Qt 5 CI build too, not only locally. The installed build here is
   Qt 6.12.0 (see the probe log's `Config:` line).
4. **The missing element schema is real but changes no outcome**: `tracks` is registered as
   `arrayProperty()` at `src/core/ControlCommandsSessionSubScenes.cpp:190`, and `arrayProperty()`
   carries no element schema at all (`src/core/ControlVocabulary.cpp:98-101`). The schema engine
   *could* express one — `checkArrayItems` (`src/core/ControlSchema.cpp:113-127`) honours `items`, and
   `"integer"` there means a whole number (`ControlSchema.cpp:75-79`) — so the finding's second
   suggested remedy is expressible. It would only **reword** the refusal ("args.tracks[0]: expected
   integer" instead of "column 1.5 is outside the grid's 3 tracks"): accept/refuse is decided by the
   same whole-number test either way. The finding's first suggested remedy, "reject
   non-integer/unconvertible values", is what the code already does.
5. **The model type cannot hold a fraction anyway**: `include/SessionModel.h:277`
   `std::vector<int> tracks;`. The save writes `QString::number(track)` and the restore reads
   `text.toInt(&ok)` (`src/core/SessionModel.cpp:191`), which refuses `"1.5"`; `SubScene::normalised`
   drops negatives (`SessionModel.cpp:165-172`).
6. **Callers and siblings are consistent**:
   - `columnsOf` has exactly one caller: `createSubScene` at
     `src/core/ControlCommandsSessionSubScenes.cpp:89` (`made.tracks = columnsOf(*model, args, &error);`).
   - The GUI entry point, "Make a Sub-scene From the Selection", passes the grid's selection object
     unchanged (`src/gui/SessionGridMenus.cpp:279-285`); its `tracks` come from grid cells, and it
     only reads `.size()` for the label.
   - The sibling restore path refuses a non-numeric or out-of-range column
     (`src/core/SessionModel.cpp:184-199`), and the existing test
     `aNonNumericSubSceneRowIsRefusedNotSceneZero` already pins that
     (`tests/src/core/SessionSubSceneTest.cpp:277-330`).

## Runtime check of the exact trigger

A temporary probe test method (never committed; reverted with `git checkout --`) called
`session.subscene_create` through `ControlRegistry::invoke`, so the production schema validation ran
first, exactly as over the control socket. Output, verbatim from `probe-1.log`:

```
QINFO  : ... PROBE one-and-a-half ok=0 kind=3 message=column 1.5 is outside the grid's 3 tracks subscenes=0
QINFO  : ... PROBE two-and-a-half ok=0 kind=3 message=column 2.5 is outside the grid's 3 tracks subscenes=0
QINFO  : ... PROBE whole-as-double ok=1 kind=0 message= subscenes=1
QINFO  : ... PROBE string-one ok=0 kind=3 message=column 1 is outside the grid's 3 tracks subscenes=1
QINFO  : ... PROBE true ok=0 kind=3 message=column true is outside the grid's 3 tracks subscenes=1
QINFO  : ... PROBE huge ok=0 kind=3 message=column 1e+100 is outside the grid's 3 tracks subscenes=1
QINFO  : ... PROBE negative-fraction ok=0 kind=3 message=column -0.5 is outside the grid's 3 tracks subscenes=1
```

| `tracks` element | reply | sub-scene created |
|---|---|---|
| `1.5` | `ok=0`, kind 3 = `InvalidArgs` | no |
| `2.5` | refused, same | no |
| `-0.5` | refused | no |
| `"1"` (string) | refused | no |
| `true` | refused | no |
| `1e100` | refused | no |
| `1.0` | accepted as column 1 | yes — correct: `1.0` **is** a whole number, and JSON has no separate integer type |

So the described defect — "1.5 is treated as a truncated integer column" — does not occur. Nothing is
silently truncated; every unconvertible value is a typed refusal that names the value and the bound.

## Why the verdict is FALSE-POSITIVE and not ALREADY-FIXED

Nothing was fixed here, and nothing needed to be. The file was created in one commit, `2ecec758f8`,
and `git show 2ecec758f8:src/core/ControlCommandsSessionSubScenes.cpp` shows the same
`value.toInt(-1)` with the same `-1` bound check. There is no earlier truncating revision on this
branch, so the behaviour the finding describes never existed at any point in this file's history.

## Commands and exit codes

Log folder `LOG = /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-72.r1/logs`; cwd is the
worktree unless noted. `CCACHE_TEMPDIR` is set only because ccache's default temp directory is
outside this session's write jail.

| # | Command | Log | EXIT |
|---|---|---|---|
| build-1-probe | `CCACHE_TEMPDIR=/home/kruzzzzy/.cache/zene-tmp/ccache-tmp-72 cmake --build build --target SessionSubSceneTest -j4` | `build-1-probe.log` | 0 |
| probe-1 | `./SessionSubSceneTest zzProbeFractionalColumn` (cwd = `build/tests`) | `probe-1.log` | 0 (3 passed; the refusals quoted above) |
| revert | `git checkout -- tests/src/core/SessionSubSceneTest.cpp` | — | 0; `git status --short` printed nothing |
| build-2-clean | `CCACHE_TEMPDIR=/home/kruzzzzy/.cache/zene-tmp/ccache-tmp-72 cmake --build build --target SessionSubSceneTest SessionSubSceneGridTest -j4` | `build-2-clean.log` | 0 |
| test-1-family | `cd build/tests && ctest -R SessionSubScene --output-on-failure` | `test-1-family.log` | 0 (2/2 passed: `SessionSubSceneTest`, `SessionSubSceneGridTest`) |
| feature-check-1 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `feature-check-1.log` | 0 (all 8 rows PASS) |
| submit-1 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-72` | `submit-1.log` | see Self-check |

Gate table, copied from `feature-check-1.log`:

```
feature-check kads-new-p21-72 (base 34b5e30a2, 0 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

## RED / GREEN

Not applicable: there is no product change, so there is no fix to prove. Procedure step 4/4b is for
a real fix; step 2 sends a not-real finding to step 6, and the runtime probe above is the check that
the described trigger is safe. No test file was added or changed (the probe was reverted).

## Self-check

1. **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
   Not applicable, and stated as such rather than claimed: there is no product change
   (`git diff` for this branch is the report only). The verdict rests on the code and a runtime
   probe, both given above, not on a test I could not honestly attribute to a fix.
2. **The test is deterministic: no wall-clock timing, sleeps or races.** No test was added. The probe
   injected the values directly (fixed JSON literals) and used no timing.
3. **The fix is at the cause and complete: every caller and sibling checked.** Nothing was changed;
   the survey is item 6 above: one caller (`:89`), the GUI entry point
   (`src/gui/SessionGridMenus.cpp:279-285`), the restore sibling
   (`src/core/SessionModel.cpp:184-199`, `:191`) and the model type (`include/SessionModel.h:277`).
4. **No collateral damage.** No product, data or format change: old projects load and re-save
   exactly as before, and the two tests in the family pass (test-1-family, EXIT=0).
5. **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the contract.**
   `src/core/ControlCommandsSessionSubScenes.cpp:69` (the `toInt(-1)` call) with `:70-74` (the
   `track < 0` refusal), plus the Qt contract for `toInt` on Qt 6 and Qt 5 (links in item 3), plus
   the observed refusals in `probe-1.log`.
6. **Sibling commands in the command files you changed.** No command file changed, so the check has
   no sibling set to list. The four `session.subscene_*` commands register their own schemas
   (`:185-206`); only `subscene_create` takes `tracks`, and it is the one examined here.
7. **submit_check output.** See the table appended below: the final run reported no FAIL.

## Other findings

- The refusal's wording — "column 1.5 is outside the grid's 3 tracks" — describes a range problem
  when the value is not an integer at all. The outcome is right and the message names both the value
  and the bound, so this is wording, not a defect. Not changed: a fix here is outside this finding,
  and the rules for this job are to change only the buggy behaviour.
- `arrayProperty()` (`src/core/ControlVocabulary.cpp:98-101`) has no element-schema parameter, though
  the validator supports `items` (`src/core/ControlSchema.cpp:113-127`). That is a vocabulary gap
  that touches many commands; it belongs to the schema vocabulary, not to this finding, and was not
  changed here.

## submit_check output

`cd <worktree> && python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-72`
(log `submit-1.log`, unpiped EXIT=0):

```
PRE-SUBMIT CHECK for new-p21-72
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p21-72.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
ASK (answer each in the report's 'Self-check' section, with the evidence):
  ?     The regression test FAILS with your product change reverted and PASSES with it (exit codes).
  ?     The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).
  ?     The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.
  ?     No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.
  ?     If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.
RESULT: PASS - submit
```

No FAIL. The five ASK items are answered in order by Self-check items 1-5.
