FIXED

# Cluster new-p12-241: Crossfade action may target a non-overlapping next clip

new-p12-241: FIXED

## Verdict and evidence (REAL)

- `src/gui/shell/ShellCommandMenus.cpp:77` (before the fix): `nextClip()` picked the
  earliest later clip solely by `other->startPosition() <= clip->startPosition()` skip
  and smallest start; no endPosition/overlap or SampleClip check.
- `src/gui/shell/ShellCommandMenus.cpp:228-230` (before the fix): `Clip* next = nextClip(clip);`
  then `fade->setEnabled(fade->isEnabled() && next != nullptr);` enabled
  "Crossfade Into Next Clip..." whenever any later clip existed, e.g. a clip at 0 len 100
  and the next at 200 (no overlap).
- `src/gui/CrossfadeEditorDialog.cpp:224` already has the correct strict predicate:
  `a->startPosition() < b->endPosition() && b->startPosition() < a->endPosition()`
  (touching is not overlapping), used by `CrossfadeEditorDialog::overlapping()` at `:236`.
- `src/gui/shell/ShellMenuEntries.cpp:177-179`: the sibling "Crossfade Editor..." entry is
  correctly gated via `CrossfadeEditorDialog::overlapping(clip)`, unlike Into-Next.
- `tests/control-socket-integration.py:1602`: downstream `clip.crossfade` already refuses
  non-overlap (`typed("clip.crossfade", {"out": first, "in": far}, "invalid_args")  # no overlap`),
  so this was a misleading-menu/enablement bug, not data corruption. The command, its
  registration and its refusal path are unchanged.

## Fix

- `src/gui/shell/ShellCommandMenus.cpp:76-90`: `nextClip` now returns only a later
  `SampleClip` that strictly overlaps `clip` (same `<` predicate as
  `CrossfadeEditorDialog.cpp:224`), earliest by start; otherwise `nullptr`. The call site
  at `:231` is typed `SampleClip*`. The `clip.crossfade` command name/form and the
  neighbouring "Crossfade Editor..." entry are untouched. Deliberately not reusing
  `CrossfadeEditorDialog::overlapping()`: it falls back to the previous clip
  (`CrossfadeEditorDialog.cpp:249`), which would reverse the directional "Into Next"
  semantics. Same-start contained clips keep the existing `<=` exclusion in `nextClip`.

## Regression test

`tests/src/gui/CrossfadeEditorTest.cpp`, slot `theMenuOffersTheEditorWhereClipsOverlap`
(fixture: `m_first` 0/192, `m_second` 144/192 overlapping, `m_alone` 960/96). It asserts
"Crossfade Into Next Clip..." is enabled on `m_first` (overlapping next), disabled on
`m_second` (next `m_alone` at 960, no overlap — this failed pre-fix) and disabled on
`m_alone` (last; cf. `tests/src/gui/DevicePanelTest.cpp:622`). It also checks the entry's
`controlCommand` is `clip.crossfade` and triggers the enabled entry, asserting its form
opens. No timing, sleeps or races: enablement is read synchronously after `populateClip`.

## Commands and exit codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p12-241.r1/logs)

| step | command | EXIT |
|---|---|---|
| RED build | `cmake --build build -j4 --target CrossfadeEditorTest > logs/build-1.log 2>&1` | 0 |
| RED test | `cd build/tests && ctest -R '^CrossfadeEditorTest$' --output-on-failure > logs/test-red-1.log 2>&1` | 8 (FAIL `theMenuOffersTheEditorWhereClipsOverlap`: `'!intoNextFromSecond->isEnabled()' returned FALSE`, CrossfadeEditorTest.cpp(169); 10 passed, 1 failed) |
| GREEN build | `cmake --build build -j4 --target CrossfadeEditorTest DevicePanelTest zene > logs/build-2.log 2>&1` | 0 |
| GREEN test | `ctest -R '^(CrossfadeEditorTest\|DevicePanelTest)$' --output-on-failure > logs/test-green-1.log 2>&1` | 0 (100% passed out of 2) |
| 4b patch | `git diff -- src/gui/shell/ShellCommandMenus.cpp > logs/fix.patch` | 0 |
| 4b reverse | `git apply -R logs/fix.patch` | 0 |
| 4b red build | `cmake --build build -j4 --target CrossfadeEditorTest > logs/build-red-proof-2.log 2>&1` | 0 |
| 4b red test | `ctest -R '^CrossfadeEditorTest$' --output-on-failure > logs/test-red-proof-2.log 2>&1` | 8 (same FAIL at CrossfadeEditorTest.cpp(169)) |
| 4b restore | `git apply logs/fix.patch` | 0 |
| 4b green build | `cmake --build build -j4 --target CrossfadeEditorTest DevicePanelTest zene > logs/build-green-proof-2.log 2>&1` | 0 |
| 4b green test | `ctest -R '^(CrossfadeEditorTest\|DevicePanelTest)$' --output-on-failure > logs/test-green-proof-2.log 2>&1` | 0 |
| GUI harness | `QT_QPA_PLATFORM=offscreen python3 tests/control-shell.py build/zene logs/harness-shots > logs/harness-1.log 2>&1` | 0 |
| shot build/run | `cmake --build build -j4 --target CrossfadeEditorTest > logs/build-shot-2.log 2>&1` (0), `./CrossfadeEditorTest theMenuOffersTheEditorWhereClipsOverlap > logs/test-shot-2.log 2>&1` (0) | 0, 0 |
| restore test | `cp logs/CrossfadeEditorTest.cpp.green.bak tests/src/gui/CrossfadeEditorTest.cpp` (0), `cmp` (0) | 0 |
| final build | `cmake --build build -j4 --target CrossfadeEditorTest DevicePanelTest zene > logs/build-final.log 2>&1` | 0 |
| final test | `ctest -R '^(CrossfadeEditorTest\|DevicePanelTest)$' --output-on-failure > logs/test-final.log 2>&1` | 0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-final.log 2>&1` | 0 (all 8 PASS) |

Note on 4b: an intermediate restore was run from `build/tests` (wrong cwd, `git apply`
0 but no change); it was detected by `git status`/`read`, re-applied from the worktree
root (EXIT 0), and the final RED/GREEN pair above (`logs/test-red-proof-2.log` EXIT 8,
`logs/test-green-proof-2.log` EXIT 0, `logs/test-final.log` EXIT 0) is the recorded proof.

## GUI evidence

The control socket has no verb that opens a clip context menu, so the menu was captured
from the widget test (temporary `grab()` lines, test file restored byte-identical,
`cmp` EXIT 0, sha256 `0480d2c1...`):
- `logs/crossfade-menu-first.png` (sha256 `910dd73a...`): `m_first` menu — "Crossfade Into
  Next Clip..." in black (enabled), next clip overlaps.
- `logs/crossfade-menu-second.png` (sha256 `cb9de99d...`): `m_second` menu — "Crossfade Into
  Next Clip..." greyed (disabled), next clip at 960 does not overlap.
Both were opened and checked this session. The required GUI harness run is
`logs/harness-1.log` EXIT 0 (`control-shell.py` on the real binary); its arrange shot is
`logs/harness-shots/shell-arrange.png` (sha256 `6ec26a95...`), which shows the shell but
not the menu, hence the widget-test captures above.

## Self-check

- **Regression test fails without the fix and passes with it.** RED `logs/test-red-1.log`
  EXIT 8; 4b reversed `logs/test-red-proof-2.log` EXIT 8 (same line 169); restored GREEN
  `logs/test-green-proof-2.log` and final `logs/test-final.log` EXIT 0, with
  `DevicePanelTest` also passing (last-clip case at DevicePanelTest.cpp:622).
- **Deterministic.** No wall-clock timing, sleeps or races. Enablement is asserted
  synchronously after `ShellCommandMenus::populateClip` builds the menu; the only
  interaction is `QAction::trigger()` on the enabled entry, whose form is found among
  top-level widgets and closed.
- **ALREADY-FIXED / FALSE-POSITIVE.** Not applicable — verdict FIXED (REAL; evidence above).
- **Fix at the cause, complete.** `nextClip` is the sole selector for this entry (one
  caller, `sampleClipMenus`); it now requires a `SampleClip` and a strict overlap, matching
  `CrossfadeEditorDialog.cpp:224` and the sibling gating in `ShellMenuEntries.cpp:177`.
  `CrossfadeEditorDialog::overlapping()` was not reused (previous-clip fallback at `:249`
  would reverse direction). The `clip.crossfade` registration/form and downstream refusal
  (`tests/control-socket-integration.py:1602`) are intact.
- **No collateral damage.** Only menu enablement changed; no saved/project data, serialisation,
  undo or render path touched. Touching clips (no strict overlap) and same-start clips
  (`<=` exclusion kept) correctly yield a disabled entry, as `clip.crossfade` requires overlap.
- **Realtime, undo and commands.** No audio-thread code changed (GUI menu construction only);
  nothing allocates/locks/waits/logs per period. No control command added or changed, so the
  ControlCommandsSnapshot canary does not move.
- **Registration and gates.** No new product file; the changed inherited file needs no new
  registration (test extended in place). `feature_check.py` EXIT 0, all 8 gates PASS
  (`logs/gates-final.log`); no new item in complexity/file-length.
- **GUI drives the visible control.** The test builds the real clip menu via
  `ShellCommandMenus::populateClip`, reads the real `QAction`'s enabled state and
  `controlCommand`, and `trigger()`s the enabled entry, asserting its form opens — it does
  not call `clip.crossfade` directly. Harness `control-shell.py` EXIT 0.

## Other findings

- The arrangement (right-click) clip menu is a separate menu builder
  (`SampleClipView`/`ClipView`); whether it offers a crossfade entry was not in this finding
  and was not changed or verified here.
- Qt 5.15 / MSVC / macOS builds were not run (Linux Qt 6.12 here only).
