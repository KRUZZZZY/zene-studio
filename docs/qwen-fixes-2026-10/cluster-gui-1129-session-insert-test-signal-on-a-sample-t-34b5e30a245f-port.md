FIXED

# Cluster gui-1129-session-insert-test-signal-on-a-sample-t-34b5e30a245f-port - the record denied an in-place waveform the tree draws in two places

## The finding, as filed (the queue's own text, read this session)

`BUG-INVENTORY.jsonl` (`/home/kruzzzzy/.local/share/zene-bunny-fix/qwen/BUG-INVENTORY.jsonl`, the
`gui-1129-session-insert-test-signal-on-a-sample-t-34b5e30a245f` row) carries more than the brief's
title. The brief's JSON has only the cluster and the title; the row has the sweep text, Luna's root
cause and `where`:

```
GUI SWEEP FAILURE (050/m0-train-56): An in-place waveform is outside the documented test-signal behavior
  expected: ... choose 'Insert Test Signal...'. Accept the defaults (position 0, length 192, kind tone)
            and confirm. -> A tone test-signal clip appears on the sample track at bar 1 (visible as a clip with a waveform).
  observed: ... A clip appeared at bar 1, but no waveform was visible in consecutive screenshots.
  root cause (Luna): The feature notes document that generated clips have no in-place waveform display.
  where: docs/050-features/Q050-343.md:60
```

So the finding is two claims, and they get separate verdicts here:

1. **"No waveform was visible"** - the clip really does paint its waveform, in place, on this branch.
   That half is a **false positive**: measured below (23 of the clip's 25 interior rows are the
   drawn band at unity, and it collapses to 1 row at -24 dB clip gain).
2. **"An in-place waveform is outside the documented test-signal behavior"** - **REAL**. The line the
   finding names said, verbatim: `- No waveform view draws the result in place; the menus are the only
   interface routes, which is stated in the rewritten limitation section.` (`docs/050-features/Q050-343.md:60`
   before this commit; the sentence was written before gui-1202 added the editor's redraw). The tree
   draws the result in place in **two** waveform views, so the documented test-signal behaviour denied
   what the product does - exactly Luna's root cause. **The verdict of this report is FIXED on that
   documentation defect, and the body says plainly which half was not a product defect.**

## Evidence 1 - the product draws the generated buffer in place (code, read this session)

- `sample.generate` makes a NEW clip and gives it the generated buffer:
  `src/core/ControlCommandsSample.cpp:265` (`sampleTrack->createClip`), `:266` (`changeLength`), `:269`
  (`generated->setSampleBuffer(std::make_shared<SampleBuffer>(sampleops::generate(...)))`).
- `SampleClip::setSampleBuffer` stores it and publishes the change:
  `src/core/SampleClip.cpp:453`, `emit sampleChanged();` at `:466`.
- The arrangement clip paints it, in place, inside the clip rectangle: `src/gui/clips/SampleClipView.cpp:657`
  (`if (sample.sampleSize() > 0)`) and `:670` (`m_sampleThumbnail.visualize(param, p)`), which draws one
  vertical line per pixel column from the column's own min/max peak - `src/gui/SampleThumbnail.cpp:54`
  (`std::minmax_element`) and `:186` (`painter.drawLine(x, yMin, x, yMax)`). A constant 440 Hz tone at
  arranger zoom puts several cycles in every column, so the drawn band is the tone's full envelope: a
  solid band **is** the waveform at this zoom, not a blank clip.

## Evidence 2 - measured in this branch's real binary, this session

`build/zene` (this worktree, rebuilt at `build-6-zene-restore.log` BUILD_EXIT=0) driven over its own
control socket with the headless recipe (`logs/probe/drive.py`, `logs/probe-drive.log` EXIT=0):
`project.new`; `track.add {type: sample}` -> `trk-9`; `sample.generate {track trk-9, position 0,
length 192, kind tone}` -> `{"clip": "clip-10", "frames": 75600, "sample_rate": 44100, "length": 192,
"position": 0}` (the menu entry's own defaults, `src/gui/shell/ShellCommandMenus.cpp:297-299`), then
`window.screenshot` -> `logs/probe/tone-unity.png`, `clip.set_gain {gain_db: -24}` and a second
`window.screenshot` -> `logs/probe/tone-quiet.png`.

Only the clip gain changed between the two pictures, so only the drawn audio can move; `logs/probe/measure.log`
EXIT=0:

```
changed pixels: 2846; x 582..706 (125 columns); y 375..399 (25 rows)
== unity, column 644
  y374-374 (1 rows): (74, 144, 226)      <- the clip's own fill
  y376-398 (23 rows): (26, 44, 66)       <- the drawn band: the tone's envelope
  y400-400 (1 rows): (74, 144, 226)      <- the clip's own fill
== quiet, column 644
  y374-385 (12 rows): (74, 144, 226)
  y387-387 (1 rows): (26, 44, 66)        <- the band collapsed with the gain
  y389-400 (12 rows): (74, 144, 226)
```

`tone-unity.png` sha256 `90382f9577ca3daea6197f07c9bf0e3a97242a4fd5f576c861e0bda46db18256`,
`tone-quiet.png` sha256 `86268d38395c1e88ee56322fa887c9e14648c16d19de13db5d836be8e41b4934`. The same
measurement as a test on this tree: `./ClipWaveformEditTest aGeneratedToneClipIsDrawnWithItsWaveform`
(`logs/test-2-measure-tone.log`, EXIT=0) prints `gui-1129: the centre column measures 11 px at unity and
0 px at -24 dB in a 160x31 view`.

## Evidence 3 - the Sample Editor is a waveform view that draws a bake's result in place

The record's sentence was written when no view re-read the clip after a destructive edit. gui-1202
added exactly that, and it is on this branch: `src/gui/SampleEditorDialog.cpp:133` connects
`SampleClip::sampleChanged` to a `m_view->setClip(m_clip)` call, and
`src/gui/SampleSelectionView.cpp:59`, `:74` rebuild the view's `SampleThumbnail` from the clip's
current source. So a bake, or a Ctrl+Z, redraws the editor's waveform in place.

That claim is not taken on trust: the new test drives it. With the `sampleChanged` wiring temporarily
removed (a negative control, reverted; `logs/negative-control.log`) the same test fails with
`Expected (Frames - 1000) : 3000 ... Actual: 4000` at `tests/src/gui/SampleEditorDocsTest.cpp:323`,
TEST_EXIT=1; with the wiring restored it passes. `git status --porcelain` after the control showed only
the two files of this fix.

## Evidence 4 - the record said the opposite (the defect this commit fixes)

`docs/050-features/Q050-343.md:60`, before this commit:

```
- No waveform view draws the result in place; the menus are the only interface routes, which is stated
  in the rewritten limitation section.
```

That is the line Luna cited, and it is false on this branch in both directions Evidence 1-3 measure.
It is now (`docs/050-features/Q050-343.md:60-68`) a statement of what the tree does: the generated
buffer is painted inside the clip at bar 1 (`SampleClipView::paintEvent` -> `SampleThumbnail::visualize`
-> `ClipWaveformEditTest::aGeneratedToneClipIsDrawnWithItsWaveform`), the Sample Editor redraws the
clip's source as soon as its audio changes (`SampleClip::sampleChanged` -> `SampleSelectionView::setClip`),
and the menus are still the only interface routes - the part of the old bullet that is true and stays.

## The fix

Two files, one defect and its pin:

| File | Change |
|---|---|
| `docs/050-features/Q050-343.md` | the known-limit bullet at `:60` now states the in-place waveform the tree draws (clip view and Sample Editor), instead of denying it. No command id, schema, description, snapshot or behaviour changed - this feature record is text. |
| `tests/src/gui/SampleEditorDocsTest.cpp` | new slot `theRecordMatchesTheWaveformTheTreeDrawsInPlace` (+ `#include "ControlVocabulary.h"` for `control::clipIdOf`): reads the record from the source tree, rejects the old sentence, requires the corrected one, and then drives the redraw the record now documents - `sample.edit_range {op delete}` through the registry must reach the OPEN editor's view (`frames()` 4000 -> 3000) and one `control.undo` must take it back (3000 -> 4000), with no `setClip`/`setRange` call in the test. |

No product code, no command, no schema, no limit, no control-command snapshot and no undo path changed.

## Test matrix

| Path | How it is covered | Result |
|---|---|---|
| Normal: the reported gesture (More > Insert Test Signal..., defaults) | `DevicePanelTest::theSampleGeneratorsMenuActionOpensItsFormAndMakesAClip` (already on the branch: triggers the real menu action, reads the form's defaults and makes the clip in one undo) plus this session's live `sample.generate` + `window.screenshot` measurement above | clip at bar 1, 23 of 25 interior rows drawn at unity |
| Reconfiguration: clip gain | live `clip.set_gain -24` above; `ClipWaveformEditTest::aGeneratedToneClipIsDrawnWithItsWaveform` (11 px -> 0 px) | band 23 rows -> 1 row |
| Reconfiguration: destructive edit + undo in the open editor | the new test's second half (4000 -> 3000 -> 4000 frames in the dialog's own view) | PASS; fails with the wiring removed (negative control) |
| Failure / refusal | untouched: no command, schema or guard changed; `sample.edit_range`'s own refusal paths are covered by the slots already in this file | n/a |
| Exhaustion | untouched: `sample.generate`'s 512 MiB generation cap and the length bounds are not touched | n/a |
| Audio thread | no code added to any render path: the diff is a markdown paragraph and one test slot | nothing added |
| Platforms | no code changed; the doc sentence is platform-free and the test reads a file relative to the binary, the way every slot in that file already does | n/a |

## Commands and exit codes (all logged; nothing piped)

Logs in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-insert-test-signal-on-a-sample-t-34b5e30a245f-port.r2/logs`.

| Command | Log | Exit |
|---|---|---|
| `cmake --build build --target SampleEditorDocsTest ClipWaveformEditTest -j4` | `build-1.log` | BUILD_EXIT=0 |
| `cd build/tests && ctest -R '^(SampleEditorDocsTest\|ClipWaveformEditTest)$' --output-on-failure` | `test-1-baseline.log` | CTEST_EXIT=0 (2/2) |
| `cd build/tests && ./ClipWaveformEditTest aGeneratedToneClipIsDrawnWithItsWaveform` | `test-2-measure-tone.log` | EXIT=0 |
| `cmake --build build --target SampleEditorDocsTest -j4` (with the new slot, doc still stale) | `build-2-red.log` | BUILD_EXIT=0 |
| `cd build/tests && ./SampleEditorDocsTest theRecordMatchesTheWaveformTheTreeDrawsInPlace` - **RED** | `test-3-red.log` | **EXIT=1** (`FAIL! ... '!record.contains("No waveform view draws the result in place")' returned FALSE`, line 308) |
| `cd build/tests && ./SampleEditorDocsTest theRecordMatchesTheWaveformTheTreeDrawsInPlace` - **GREEN** (record corrected) | `test-4-green.log` | **EXIT=0** |
| `cmake --build build --target SampleEditorDialogTest -j4` | `build-3-sibling.log` | BUILD_EXIT=0 |
| `cd build/tests && ctest -R '^(SampleEditorDocsTest\|ClipWaveformEditTest\|SampleEditorDialogTest)$' --output-on-failure` | `test-6-family.log` | CTEST_EXIT=0 (3/3) |
| `git diff -- docs/050-features/Q050-343.md > logs/fix.patch` | `step4b.log` | DIFF_EXIT=0 |
| `git apply -R logs/fix.patch` (the product hunk reverted, test kept) | `step4b.log` | APPLY_REVERSE_EXIT=0 |
| `cmake --build build --target SampleEditorDocsTest -j4` | `build-4-reverted.log` | BUILD_EXIT=0 |
| `cd build/tests && ./SampleEditorDocsTest theRecordMatchesTheWaveformTheTreeDrawsInPlace` - **RED again** | `test-7-red-after-revert.log` | **EXIT=1** (same assertion, line 308) |
| `git apply logs/fix.patch` | `step4b-restore.log` | APPLY_EXIT=0 |
| `cmake --build build --target SampleEditorDocsTest -j4` | `build-5-restored.log` | BUILD_EXIT=0 |
| `cd build/tests && ./SampleEditorDocsTest theRecordMatchesTheWaveformTheTreeDrawsInPlace` - **GREEN again** | `test-8-green-after-restore.log` | **EXIT=0** |
| negative control: the editor's `sampleChanged` wiring removed, rebuilt, same slot | `negative-control.log` | BUILD_EXIT=0, **TEST_EXIT=1** (`Expected (Frames - 1000) : 3000`, `Actual : 4000`, line 323) |
| `cmake --build build --target zene SampleEditorDocsTest -j4` (after restoring the control) | `build-6-zene-restore.log` | BUILD_EXIT=0 |
| `cd build/tests && ./SampleEditorDocsTest theRecordMatchesTheWaveformTheTreeDrawsInPlace` | `test-9-green-final.log` | EXIT=0 |
| `ZENE_PROBE_SOCK=/dev/shm/gui1129.sock python3 logs/probe/drive.py <worktree>` | `probe-drive.log` | EXIT=0 |
| `python3 logs/probe/measure.py logs/probe` | `probe/measure.log` | EXIT=0 |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | GATES_EXIT=0 |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-insert-test-signal-on-a-sample-t-34b5e30a245f-port` (before the commit) | `submit-1-precommit.log` | SUBMIT_EXIT=1 - the three FAILs are the uncommitted state (no commit on the branch, dirty tree, the test change not in the committed diff) |
| the same command after the fix commit `3f45457b6a` | `submit-2.log` | **SUBMIT_EXIT=0, `RESULT: PASS - submit`** (every mechanical row PASS, no FAIL left) |
| the same command on the tree at `fc3a9c380d` (`git status` clean) | `submit-3-final.log` | **SUBMIT_EXIT=0, `RESULT: PASS - submit`**; the `git status --porcelain` logged straight after it printed nothing |
| the same command on the tree at `c9b6cc6223`, which is this report's commit plus the wording of these last rows - the only difference from `HEAD` is this file | `submit-4-at-head.log` | **SUBMIT_EXIT=0, `RESULT: PASS - submit`**, `git rev-parse HEAD` = `c9b6cc6223e2cc679656976178a406338151d6d5` (the proof manifest's `commit`), and the `git status --porcelain` after it printed nothing |

The gate table (`gates-1.log`, base `8e48d6bd3`, 2 changed files):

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

## Self-check

**ASK - The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
`git diff -- docs/050-features/Q050-343.md > logs/fix.patch` (DIFF_EXIT=0) then `git apply -R
logs/fix.patch` (APPLY_REVERSE_EXIT=0), rebuild (BUILD_EXIT=0) and run: `EXIT=1`, the FAIL at
`SampleEditorDocsTest.cpp(308)` (`logs/test-7-red-after-revert.log`). `git apply logs/fix.patch`
(APPLY_EXIT=0), rebuild (BUILD_EXIT=0) and run: `EXIT=0` (`test-8-green-after-restore.log`). The test
also fails when the behaviour it pins is broken, not only when the prose is stale: with the editor's
`sampleChanged -> setClip` wiring removed it fails at `:323` with `Expected (Frames - 1000) : 3000`,
`Actual : 4000` (`negative-control.log`, TEST_EXIT=1; the file was restored and `git status` showed
only this fix's two files).

**ASK - The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
values it uses).** No sleeps, timers or threads. The values are the fixture's own: `init()` builds a
4000-frame ramp (`Frames`, `Rate`) on a new `SampleClip` and opens `new SampleEditorDialog(m_clip)`;
the test sets no time and waits for nothing. The behaviour half is a synchronous sequence: one
registered `sample.edit_range` call, whose `setSampleBuffer` emits `sampleChanged` (`SampleClip.cpp:466`)
on the same thread, so the dialog's direct connection has run by the time the call returns; then one
`control.undo`. The prose half reads `docs/050-features/Q050-343.md` from the source tree the binary
sits in, with the same `readDoc` helper the file's other slots use.

**ASK - The fix is at the cause and complete: every caller and sibling of what you changed was checked
and stays consistent.** The cause is the sentence at the finding's `where`; it is replaced, not
supplemented. Every place that carried the same claim was checked: `docs/KNOWN-LIMITATIONS.md`'s
`sample.*` section no longer contains it (Q050-343's own rewrite already replaced it with the menu
routes; read at `docs/KNOWN-LIMITATIONS.md:2540-2543`), and the command descriptions in
`src/core/ControlCommandsSample.cpp:205-217` never made the claim. The two other hits are historical
records of what their own units did - `docs/qwen-fixes-2026-10/cluster-Q050-343.md:124` and
`docs/RELEASE-NOTES-v0.3.0-alpha.md:3188` - left untouched (see Other findings). The behaviour the
record now describes has two callers of the drawn view, both checked against the code:
`SampleClipView::paintEvent` (`src/gui/clips/SampleClipView.cpp:657-670`) and the Sample Editor's
`SampleSelectionView` (`src/gui/SampleEditorDialog.cpp:133` -> `SampleSelectionView.cpp:59-74`); the
warped-clip sibling `paintWarpedWaveform` (`SampleClipView.cpp:670`) is a different draw for warped
clips and is untouched. No command was added or renamed, so no sibling command is affected.

**ASK - No collateral damage: old projects and saved data still load as before, and any limit or check
you added does not hit other callers that legitimately exceed it.** Nothing that persists, loads,
renders or allocates changed: the diff is one markdown paragraph plus one test slot in an existing
test file (`git diff --stat`: 2 files). No save format, no default, no limit and no gate was touched,
so old projects load exactly as before and no caller can hit a new limit. The three ctests run above
(`SampleEditorDocsTest`, `SampleEditorDialogTest`, `ClipWaveformEditTest`) all pass, which is the area
this record documents.

**ASK - If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
contract that shows it.** The verdict is FIXED, and the false-positive half of the finding is stated
in the Decision with its code: the clip paints the generated buffer in place
(`src/gui/clips/SampleClipView.cpp:657`, `:670`, `src/gui/SampleThumbnail.cpp:54`, `:186`) and the
measured band at `logs/probe/measure.log`. The one claim that *was* false was the record's own sentence,
fixed at `docs/050-features/Q050-343.md:60-68`.

## Other findings

- `docs/qwen-fixes-2026-10/cluster-Q050-343.md:124` and `docs/RELEASE-NOTES-v0.3.0-alpha.md:3188`
  still repeat the older "no waveform view" wording. They are a unit's report and the release notes
  for a past alpha: records of what those units built, not the current contract, so they are not
  rewritten here.
- Two earlier lanes read this same sweep step as a pure false positive
  (`docs/qwen-fixes-2026-10/cluster-gui-1129-session-c-sample-track-insert-test-signa-34b5e30a245f.md`,
  `docs/qwen-fixes-2026-10/cluster-gui-1201-session-insert-test-signal-on-a-sample-t-e7d694fc07a6.md`).
  Both were right that the band is the waveform and both noticed the doc sentence was what misled the
  sweep - and both left it in place. This commit is that sentence corrected, which is the part of the
  finding that was still open.
- At unity gain the clip's interior is almost all band, so a clip overlay drawn on the same rows is
  easy to miss: `logs/probe/measure.log` shows a second colour in 8 of the clip's 125 columns on the
  interior row it sampled. Cosmetic, unrelated to the documented behaviour, not changed.
