FALSE-POSITIVE

# Cluster new-p21-39: "scale.define accepts fractional degrees by truncating them"

## The finding

> `degree.toInt(-1)` truncates a fractional array element (e.g. 1.5 -> 1) instead of refusing
> it; the untyped `degrees` array is not validated element-by-element for integer-ness.
> When `scale.define` is called with degrees containing a non-integer number, it silently
> defines a scale from truncated values.

## Verdict

The premise is not Qt's behaviour. `QJsonValue::toInt(int defaultValue)` returns the default
when the value is not a whole number; it does not cast or truncate. So `1.5` becomes `-1`, the
very next line refuses it, and no scale is defined. This holds on both Qt generations this
tree supports: Qt 6 (this lane's build) and Qt 5.15 (the tree's default configuration), and it
was measured on both this session. The command was also driven over the real control socket:
every non-integer element type is refused with `invalid_args` and `scales/custom` is left
untouched.

## Code evidence (read this session)

- `src/core/ControlCommandsNoteHarmony.cpp:175` — `const int offset = degree.toInt(-1);`.
  That is `QJsonValue::toInt(int defaultValue)`, whose contract is "If type() is not Double or
  the value is not a whole number, the defaultValue will be returned"
  (<https://doc.qt.io/qt-6/qjsonvalue.html#toInt>, read through the Qt documentation tool this
  session). For `1.5` the result is the default `-1`, not `1`.
- `src/core/ControlCommandsNoteHarmony.cpp:176` — `if (offset < 0 || offset > 11) { return
  ControlResult::failure(ControlErrorKind::InvalidArgs, ...); }`. The refusal happens inside the
  loop, before `setCustomScales(all)` at `:183` and before `addUndoStep(...)` at `:184`, so a
  refused call writes nothing and records no undo step. `:182` also returns early when the
  request would not change the store.
- `src/core/ControlCommandsNoteHarmony.cpp:163-190` is the only writer of the custom-scale
  store: `setCustomScales` (`:183`, `:184`) has no other production caller
  (`ControlScaleSupport.cpp:69` defines it; the only other calls in the tree are in tests).
- The reader is a second, independent guard for persisted data:
  `src/core/ControlScaleSupport.cpp:75-85` `customScaleDegree()` refuses anything that is not a
  whole semitone offset in 0..11 (non-double, non-finite, out of range, or `semitones !=
  static_cast<int>(semitones)`), and `scaleDegreesOf` (`:87`) drops it. That half is already
  covered by `tests/src/core/ControlNoteScaleVerbsTest.cpp:755-819`
  (`malformedCustomScaleEntriesAreIgnored`, which includes 2.5, -0.5 and 11.5).
- `src/core/ControlCommandsNoteHarmony.cpp:192` `listCustom` (`scale.custom`) reports exactly
  what was stored — the probe below reads it back.
- The GUI entry point `src/gui/noteeditor/NoteEditorMenus.cpp:110` runs the same registered
  `scale.define`; there is no second handler.

## Measured (this session, logs in the run's log folder)

| Where | Result | Log |
| --- | --- | --- |
| Qt 6.12.0 (this lane's build), `toInt(3.0,-1)=3`, `toInt(1.5,-1)=-1`, `toInt(-0.5,-1)=-1`, `toInt(11.5,-1)=-1` | whole numbers only, no truncation; `RUN_EXIT=0` | `qt6-toint-probe.log` |
| Qt 5.15.19 (`libQt5Core.so.5`, the default `WANT_QT6=OFF` configuration), same four values | identical; `RUN_EXIT=0` | `qt5-toint-probe.log` |
| Built `build/zene`, `scale.define {degrees:[0,1.5,7]}` over the control socket | `ok:false`, `invalid_args` "each degree is 0..11 semitones"; then `scale.custom` -> `{}` | `repro-1-scale-define.log`, `EXIT=0` |
| Built `build/zene`, all eight non-integer element types: `1.5`, `-0.5`, `11.5`, `"3"`, `true`, `null`, `{}`, `[3]` | all eight refused `invalid_args`; `scale.custom` -> `{}`; whole `2.0` accepted as `[0,2,7]` in the first probe | `repro-2-scale-define-types.log`, `EXIT=0` |

Qt 5 source, qtbase 5.15 branch (`qjsonvalue.cpp`, fetched this session,
<https://raw.githubusercontent.com/qt/qtbase/5.15/src/corelib/serialization/qjsonvalue.cpp>;
the same code is in `v5.15.2`):

```cpp
int QJsonValue::toInt(int defaultValue) const
{
    switch (t) {
    case QCborValue::Double: {
        const double dbl = toDouble();
        int dblInt;
        convertDoubleTo<int>(dbl, &dblInt);
        return dbl == dblInt ? dblInt : defaultValue;
    }
    ...
```

`option(WANT_QT6 "Build with experimental Qt6 support" OFF)` at `CMakeLists.txt:142` makes Qt 5
the default configuration, so the Qt 5 probe is the one that matters for shipped builds; the
Qt 6 probe is this lane's binary.

## The "untyped `degrees` array" half

True as a statement about the schema — `arrayProperty()` is `{"type":"array"}`
(`src/core/ControlVocabulary.cpp:98-101`) and declares no `items` — but it is not a defect here:
the handler validates each element before converting and before any write
(`ControlCommandsNoteHarmony.cpp:173-177`), and the probe above shows every non-integer type
refused. The tree validates element types in handlers on purpose in the same way for other
array arguments, e.g. `session.setlist`'s `allPaths()`
(`src/core/ControlCommandsSessionPerform.cpp:229-241`). Adding an `items` schema would change
the published args schema (and the MCP snapshot's description of `scale.define`) without
changing any behaviour, so it is not part of a not-real verdict.

## Test matrix (what a fix would have had to exercise, and what is already observed)

- Normal path: whole degrees, including integer-valued doubles (`2.0`), define the scale; the
  root is prepended when missing; duplicates collapse (`ControlCommandsNoteHarmony.cpp:177-180`;
  observed `[0,2.0,7]` -> `[0,2,7]`). Existing coverage:
  `tests/src/core/NoteToolsTest.cpp:265-268`.
- Failure path: fractional, string, boolean, null, object and array elements are refused with
  `invalid_args`, and nothing is written (observed, 8/8, `repro-2-scale-define-types.log`).
  Out-of-range whole values (12) are refused (`repro-1-scale-define.log`;
  `NoteToolsTest.cpp:270-271`).
- Exhaustion / reconfiguration: `scale.define` without `degrees` removes the scale
  (`:169`), a no-op call returns without a step (`:182`), the inverse restores the previous
  store (`:183-188`). A refused element returns at `:176`, before all three.
- Audio thread: this is a control-thread handler; it touches no render code, and no change was
  made, so nothing new allocates, locks or logs on the audio path.
- Supported platforms: Qt 5.15 (default) and Qt 6 were both measured; macOS/MSVC build the same
  `QJsonValue` API. No Qt-6-only call is involved.

A regression test cannot be written for this on either Qt: a test that a fractional degree is
refused passes on the unmodified tree (it is the behaviour), so there is no RED to show. No
product or test file was changed.

## Commands and exit codes

| Step | Command | EXIT |
| --- | --- | --- |
| Qt 6 probe | `g++ -std=gnu++20 -fPIC /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-39.r1/logs/toint-probe.cpp -o probe-qt6 $(pkg-config --cflags --libs Qt6Core)` | COMPILE_EXIT=0 |
| | `./probe-qt6` | RUN_EXIT=0 |
| Qt 5 probe | `g++ -std=gnu++20 -fPIC /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-39.r1/logs/toint-probe.cpp -o probe-qt5 $(pkg-config --cflags --libs Qt5Core)` | COMPILE_EXIT=0 |
| | `./probe-qt5` | RUN_EXIT=0 |
| End-to-end 1 | `QT_QPA_PLATFORM=offscreen python3 /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-39.r1/logs/probe-scale-define.py build/zene` | EXIT=0 |
| End-to-end 2 | `QT_QPA_PLATFORM=offscreen python3 /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-39.r1/logs/probe-scale-define-types.py build/zene` | EXIT=0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-39` | EXIT=0 (see below) |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-39 new-p21-39` | EXIT=0, `RESULT: PASS - submit` (see below) |

No build was run: no product source changed, so `build/zene` is the tree as checked out
(`005dcb2171`). Step 4b (revert the product patch, rebuild, RED) does not apply to a not-real
verdict.

## Gates

| Command | Result |
| --- | --- |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-39` | log `gates-1-feature-check.log`; table copied below |

```
feature-check kads-new-p21-39 (base 005dcb217, 1 changed files; logs in .../build/feature-check)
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

The shell printed `EXIT=0` for that run (log `gates-1-feature-check.log`, unpiped exit code).

| Command | Result |
| --- | --- |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-39 new-p21-39` | log `gates-2-submit-check.log`, shell `EXIT=0`; every item PASS, `RESULT: PASS - submit` |

Re-run unchanged after the last report commit (log `gates-4-submit-check-final.log`,
`SUBMIT_EXIT=0`, `RESULT: PASS - submit`), because the check is run again when the session
ends.

```
PRE-SUBMIT CHECK for new-p21-39
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p21-39.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
RESULT: PASS - submit
```

## Self-check

- **The regression test fails with the product change reverted and passes with it:** not
  applicable — there is no product change, so there is nothing to revert. A test asserting that
  a fractional degree is refused passes on the tree as it stands (`repro-1`, `repro-2`), which is
  exactly the "test that proves nothing" the brief rejects; that is why none was added.
- **The test is deterministic:** no test was added. The two probes are deterministic: fixed
  argument vectors, no timing, no sleeps, no threads; the socket probe waits for readiness with
  the harness's existing `wait_for_socket`/`wait_ready`, not with a sleep.
- **The fix is at the cause and complete:** there is no fix. Checked for the cause anyway: the
  conversion at `ControlCommandsNoteHarmony.cpp:175` cannot truncate, the range check on `:176`
  refuses before any write, `defineScale` is the only writer of the store, the reader
  (`ControlScaleSupport.cpp:75-85`) refuses stored fractions independently, and the GUI path
  (`NoteEditorMenus.cpp:110`) reaches the same handler.
- **No collateral damage:** no product, schema or test file changed; this commit adds only this
  report, so old projects, the config file and saved scales are untouched.
- **If ALREADY-FIXED or FALSE-POSITIVE, the code or contract that shows it:**
  `src/core/ControlCommandsNoteHarmony.cpp:175-176` plus `QJsonValue::toInt`'s documented
  contract (<https://doc.qt.io/qt-6/qjsonvalue.html#toInt>) and the qtbase 5.15 source quoted
  above; measured on Qt 6.12.0 and Qt 5.15.19 and through the built binary (logs named above).
- **Sibling commands in the command files changed:** no command file changed. The scale family
  was checked by hand: `scale.define` (the only writer), `scale.custom` (`:192`, reads the
  store), `scale.set` / `scale.root_set` / `scale.snap_notes` (read through `scaleDegreesOf`,
  which refuses stored fractions). The sibling `customScaleDegree` reader already has the
  explicit whole-number rule this finding asked to add to the writer.

## Other findings

- The refusal message for a non-integer degree is `each degree is 0..11 semitones`
  (`ControlCommandsNoteHarmony.cpp:176`), which is misleading for `1.5`: it is inside 0..11 but
  not whole. A "whole number of semitones" wording (and an `items` schema to reject it before
  the handler) would read better. Wording only, no behaviour change; not fixed here.
- No test drives `scale.define` with a fractional degree. The contract holds because of
  `QJsonValue::toInt`, not because of an assertion in the suite; the reader's own fractional
  cases are covered (`ControlNoteScaleVerbsTest.cpp:755-819`). Not added here, because a
  characterisation test is not a fix and this verdict changes no code.
