FIXED

Cluster new-p9-305: erase and mute strokes can skip notes on sparse paths.

## Verdict and evidence

REAL, fixed. Two defects in the shared erase/mute stroke walk:

1. Sampling step larger than the stated 2 px. Pre-fix
   `src/gui/noteeditor/NoteCanvasGestures.cpp:154` computed
   `steps = max(1, max(|dx|,|dy|) / 2)` with integer division, so a 3 px move got
   1 step (a 3 px jump), 7 px got 3 steps, etc. The comment above it
   (`NoteCanvasGestures.cpp:149`) promises a 2-pixel step.
2. Release segment never sampled. `mouseReleaseEvent`
   (`src/gui/noteeditor/NoteCanvasInput.cpp`, pre-fix :365-381) updated
   `m_currentPos` to the release point and committed the drag directly. The Paint
   stroke already sampled its release segment (`paintAlong(from, m_currentPos)`,
   now :371); Erase and Mute called only `strokeAlong` from `mouseMoveEvent`
   (:296). A stroke released at a new position with no final move event therefore
   never marked notes between the last move and the release.

Fix (smallest change at the cause):

- `src/gui/noteeditor/NoteCanvasGestures.cpp:154-155`: step count is now
  `max(1, (span + 1) / 2)` (ceil(span/2)), guaranteeing samples at most 2 px apart
  on the dominant axis. Verified arithmetically for every span/component in
  [-500, 500] with Qt's rounding `QPoint` division: no successive sample pair
  (start included) exceeds 2 px Chebyshev distance.
- `src/gui/noteeditor/NoteCanvasInput.cpp:370`: on release, an Erase or Mute drag
  now runs `strokeAlong(from, m_currentPos)` before `commitDrag`, mirroring the
  Paint stroke's existing release sampling at :371. For Mute this also lets
  `markStroke` set `m_muteTo` from the first note crossed on the release segment.

Siblings checked: `strokeAlong` has exactly two callers - `mouseMoveEvent`
(NoteCanvasInput.cpp:296) and the new release call (:370). Draw/Move/Resize/Band
commit from `m_currentPos` at release, so the release position already counted
for them; Slice spans press-to-release rows in `commitSlice`. Paint already
sampled on release. No other caller uses the old step formula.

## Regression tests

Three new slots in `tests/src/gui/NoteEditorTest.cpp` (fixture: 1 px/tick, notes
added at tick 300, key 62; geometry computed from the canvas's own `noteRect` at
runtime, with preconditions asserted so a geometry change fails loudly rather
than silently passing):

- `anEraseStrokeSamplesEveryTwoPixelsOnASparseMove` (:422): a 3 px move from
  `(rect.left()-1, rect.top()+2)` to `(rect.left(), rect.top()-1)`. Press and end
  points are outside the note (`noteAt == nullptr` asserted); the middle sample
  lands exactly on the note's top-left corner. Old count (1 step) sampled only
  the end (above the note) and missed it; ceil gives 2 steps and hits the corner.
  Also asserts one undo restores the note. Saves before/after canvas grabs when
  `ZENE_GUI_EVIDENCE` is set (the repo's existing evidence pattern,
  NoteEditorFlTest::keepEvidence).
- `anEraseStrokeSamplesItsReleaseSegment` (:463): press 16 px left of the note,
  release at its centre with no move event. Note must be erased; one undo restores.
- `aMuteStrokeSamplesItsReleaseSegment` (:488): same geometry with the Mute tool.
  Note must be muted; one undo unmutes.

All three drive the real canvas with QTest mouse press/move/release events - no
sleeps, no wall clock, no control-command shortcut.

## Commands and EXIT codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-305.r1/logs`
($L below). Builds use `-j4`; ctest runs from `build/tests`.

| # | Command | Log | EXIT |
|---|---------|-----|------|
| 1 | `cmake --build build --target NoteEditorTest -j4` (first RED build; the shared build guard held it past the 45 min wait and the shell timeout terminated the compile) | build-1.log | terminated by timeout (130-class) |
| 2 | `cmake --build build --target NoteEditorTest -j4` (retry) | build-2.log | 0 |
| 3 | `./NoteEditorTest anEraseStrokeSamplesEveryTwoPixelsOnASparseMove anEraseStrokeSamplesItsReleaseSegment aMuteStrokeSamplesItsReleaseSegment` (RED, pre-fix product code; sparse-test geometry was later corrected for Qt's rounding `QPoint` division, see Self-check 2) | test-1.log | 3 |
| 4 | `cmake --build build --target NoteEditorTest NoteEditorFlTest zene -j4` (with fix) | build-3.log | 0 |
| 5 | same three slots (GREEN, old sparse geometry) | test-2.log | 1 (sparse slot still failed: Qt rounds `path*i/steps`, sample was (301,128) not the corner (300,129) - confirmed by temporary qDebug in test-3/test-4.log, instrumentation then removed) |
| 6 | debug builds of the sparse slot | build-4.log, build-5.log | 0, 0 |
| 7 | `./NoteEditorTest anEraseStrokeSamplesEveryTwoPixelsOnASparseMove` (debug) | test-3.log, test-4.log | 1, 1 |
| 8 | `cmake --build build --target NoteEditorTest NoteEditorFlTest zene -j4` (corrected sparse geometry, debug removed) | build-6.log | 0 |
| 9 | same three slots (GREEN) | test-5.log | 0 |
| 10 | `git diff -- src/gui/noteeditor/NoteCanvasGestures.cpp src/gui/noteeditor/NoteCanvasInput.cpp > $L/fix.patch && git apply -R $L/fix.patch` | fix.patch | 0 |
| 11 | `cmake --build build --target NoteEditorTest -j4` (fix reverted) | build-7.log | 0 |
| 12 | same three slots (RED proof) | test-6.log | 3 |
| 13 | `git apply $L/fix.patch` | - | 0 |
| 14 | `cmake --build build --target NoteEditorTest NoteEditorFlTest zene -j4` (fix restored) | build-8.log | 0 |
| 15 | same three slots (GREEN proof) | test-7.log | 0 |
| 16 | `ctest -R "NoteEditorTest\|NoteEditorFlTest" --output-on-failure` (from build/tests) | test-8.log | 0 (100% tests passed out of 2) |
| 17 | `cmake --build build --target NoteEditorTest NoteEditorFlTest zene -j4` (final test file with evidence grabs) | build-9.log | 0 |
| 18 | `ZENE_GUI_EVIDENCE=$L/gui ./NoteEditorTest <three slots>` (evidence run) | test-9.log | 0 |
| 19 | regenerate fix.patch, `git apply -R` it | fix.patch | 0 |
| 20 | `cmake --build build --target NoteEditorTest -j4` (fix reverted, final test) | build-10.log | 0 |
| 21 | same three slots (final RED proof) | test-10.log | 3 |
| 22 | `git apply $L/fix.patch` | - | 0 |
| 23 | `cmake --build build --target NoteEditorTest NoteEditorFlTest zene -j4` (fix restored) | build-11.log | 0 |
| 24 | `ctest -R "NoteEditorTest\|NoteEditorFlTest" --output-on-failure` (from build/tests, final family run) | test-12.log | 0 (100% tests passed out of 2: NoteEditorTest, NoteEditorFlTest) |
| 25 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | feature-check.log | 0 |

Final RED proof (test-10.log), verbatim failures:

```
FAIL!  : NoteEditorTest::anEraseStrokeSamplesEveryTwoPixelsOnASparseMove() 'noteAt(m_clip, start, key) == nullptr' returned FALSE. (the corner the sparse move crossed was not erased)
FAIL!  : NoteEditorTest::anEraseStrokeSamplesItsReleaseSegment() 'noteAt(m_clip, start, key) == nullptr' returned FALSE. (the note on the release segment was not erased)
FAIL!  : NoteEditorTest::aMuteStrokeSamplesItsReleaseSegment() 'crossed->muted()' returned FALSE. (the note on the release segment was not muted)
Totals: 2 passed, 3 failed, 0 skipped, 0 blacklisted
```

Gates (feature-check.log), RESULT: PASS, EXIT=0: fork-sources, all-sources-reproduce,
no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity and
file-length all PASS (complexity/file-length: no new item in the changed files).

## GUI evidence

Changed entry points are the canvas mouse handlers. The control socket has no
pixel-mouse command for the canvas, so - as with NoteEditorFlTest's existing
evidence grabs - the interaction is driven by QTest mouse events on the real
`NoteCanvas` widget and the resulting canvas state is grabbed (command #18,
EXIT=0). I opened both PNGs:

- `$L/gui/erase-sparse-before.png` sha256 `4bd4edfa5eafe201a35a45e7a496f1f7d431eb1b6584541101f94361de3d4cd2`:
  the teal D5 note (tick 300, key 62) on its row before the 3 px corner-crossing
  erase move.
- `$L/gui/erase-sparse-after.png` sha256 `f002288af0d6579ef9ed70abc4a4c862cacec8a8a2742ab807456dccefcd22cc`:
  the same crop after press/move/release - the note is gone, the row is empty.

## Registration

No new product or test files: no `tests/fork-sources.txt` /
`tests/upstream-modifications.txt` change is needed, and the fork-sources gate
passes (feature-check.log). No header changed, so no other target needed a
rebuild for ABI reasons; `zene`, `NoteEditorTest` and `NoteEditorFlTest` were
rebuilt together (build-11.log, EXIT=0).

## Self-check

1. **Red/green proof.** With the product hunk reverse-applied from fix.patch the
   final tests fail (test-10.log, EXIT=3, failures quoted above); with it applied
   they pass (test-12.log ctest family EXIT=0, and the three slots in test-9.log
   EXIT=0). Both directions were run this session from the build tree.
2. **Deterministic, no timing.** The slots inject QTest mouse events at canvas
   coordinates derived from `noteRect` at runtime and assert the resulting clip
   state. No sleeps, timers or wall clock. One correction was needed mid-work:
   Qt's `QPoint::operator/` rounds (`qRound`) rather than truncating, which the
   first sparse geometry missed (extra sample at (301,128), test-3/test-4.log);
   the final geometry was re-derived with rounding interpolation (middle sample
   `(rect.left(), rect.top())`) and its preconditions are asserted in the slot.
3. **Cause and completeness.** The step formula is the single place the 2 px
   promise was broken (NoteCanvasGestures.cpp:155 now ceilings); the release
   handler is the single place Erase/Mute dropped the final segment, and it now
   mirrors Paint's existing release sampling (:370-371). Both Erase and Mute go
   through `strokeAlong`, and both are tested. Undo stays one step: the extra
   release samples only add ids to the same `m_strokeIds` set committed by the
   existing single `note.remove_many` / `note.edit` (the slots assert a single
   `control.undo` restores).
4. **No collateral damage.** The step change only ever adds samples on odd spans
   (even spans, span 0/1/2, and the `noteAt` wider-target fallback are unchanged);
   the release change only marks notes the stroke path actually crosses, exactly
   as a final move event to the same point would have. A click with no movement
   now samples its own point once, which the press already marked, so plain
   clicks are unchanged. No saved data, project format, command or limit is
   touched; no new files.
5. **Realtime/undo/commands.** All changed code runs on the GUI thread in mouse
   handlers. Nothing allocates beyond the existing per-gesture vector inserts in
   `markStroke`, nothing locks, waits or logs on the audio thread (no audio code
   touched), and no `ControlCommands`/snapshot file is changed. The temporary
   qDebug instrumentation used for diagnosis was removed before the final build
   (build-9/11.log); `git diff` on the product files is exactly fix.patch.
6. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: verdict is FIXED,
   with the pre-fix code quoted at the top and the red runs above.

## Other findings

- The Audition (Play) tool's `scrubTo` also runs only on move events, not on
  release. That is transient auditioning (no notes are marked or committed), so
  it is outside this finding; left unchanged.
- Qt's rounding `QPoint` division in `strokeAlong` means sampled points can sit
  up to half a pixel off the ideal line; with the ceiling step count the
  successive-sample gap still never exceeds 2 px (verified arithmetically).
  Not changed here.
