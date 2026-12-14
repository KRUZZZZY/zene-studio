FIXED

# cluster new-p20-11-port - Port: Cropping may leave a warp marker at the exclusive end of the retained range

## Verdict: REAL (one off-by-one, in `sample.crop`)

`sample.crop` keeps the clip's played window [sourceIn, sourceOut) and discards everything
outside it. Its warp-marker guard was:

- `src/core/ControlCommandsSampleTools.cpp:92` (before the fix):
  `markers[markers.size() - 1].sourceFrame > window.sourceOut`

The window is half-open (`include/SampleWindow.h:37-39`: "sourceOut is one past the last",
so the window holds frames sourceIn..sourceOut-1). A marker with `sourceFrame == sourceOut`
is therefore already outside the retained range, but `>` let it pass: the crop proceeded,
the new buffer held frames [sourceIn, sourceOut), and the marker stayed pinned at
`sourceOut` - one past the new source's last frame (a frame the source no longer holds),
exactly the "pin a different frame, or one the source no longer holds" failure the guard's
own comment describes at :90. The fix is `>=` (with the comment updated to say so).

Reachable: `WarpMarkers::set` (`include/WarpMarkers.h:284`) and `SampleClip::setWarpMarkers`
(`src/core/SampleClip.cpp:711`) validate only monotonicity, and the wire reader
(`src/core/ControlCommandsWarp.cpp:209`) allows any frame 0..MaxSchemaInteger, so a marker
at `sourceOut` is a legal set. The RED run below drove the product through `sample.crop`
with such a marker and the crop returned Ok.

## Siblings checked (no other instance of the pattern)

- `sample.edit_range` op `crop` (`src/core/ControlCommandsSampleRange.cpp:158`): refuses
  whenever the clip has ANY marker (`if (op == "crop") return true;`) - already stricter,
  no exclusive-end case. Its `delete` path (`:160-162`, last marker `>= from`) and
  `reverse` path (`markerInRange`, half-open [from, to), :140-148) use the correct
  half-open comparisons.
- `range.crop` (`src/core/ControlCommandsRange.cpp:264-273`) is a timeline (tick) crop
  over clips via `arrangement::cropToRange` (`src/core/ArrangementEdits.cpp:186`): it
  splits and deletes whole clips; it does not re-base source frames, so no marker is
  stranded. Not this bug.
- `clip.process` (`src/core/ControlCommandsClipProcess.cpp:137-152`) rescales the window
  into the new buffer's frames but does not move markers - pre-existing behaviour outside
  this finding, unchanged here.
- GUI `warpWaveformSegments` (`src/gui/clips/SampleClipWarpEdit.cpp:132`) uses
  `> sourceIn && < sourceOut` for display cut points only; nothing is persisted.
- `SampleFrameEdits` trims are refused for warped clips entirely
  (`frameEditable`, `src/core/SampleFrameEdits.cpp:175-180`).
- `sample.make_unique` swaps the whole source (from 0 to size) and keeps the window
  (`src/core/ControlCommandsSampleTools.cpp:109`): no frame is dropped, no end is crossed.

## Fix

- `src/core/ControlCommandsSampleTools.cpp:92`: `> window.sourceOut` -> `>= window.sourceOut`;
  comment at :90-91 now states the half-open reason. One character of behaviour, no new
  command, no audio-thread code, refusal writes nothing and pushes no undo step (it returns
  before `swapIn`'s checkpoint at :76). Both changed files are already registered
  (fork-NEW: `src/core/ControlCommandsSampleTools.cpp` tests/fork-sources.txt:1995;
  `tests/src/core/ControlSampleCropWindowTest.cpp` tests/fork-sources.txt:2957), so no
  registration change; the gate confirms this.

## Test

`tests/src/core/ControlSampleCropWindowTest.cpp`,
`cropRefusesAMarkerAtItsExclusiveEnd` (new slot): a generated tone clip with window
[0, size/2) and markers {0, size/2} (the last exactly at sourceOut) -> `sample.crop` is
Refused, source length and marker count unchanged; then the last marker moved to
sourceOut-1 (last kept frame) -> the same crop applies and the source is size/2 frames.
Deterministic: fixed frames from `sample.generate`, invoked synchronously through
ControlRegistry; no timing, sleeps or threads.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p20-11-port.r2/logs)

- RED (test added, no fix): `cmake --build build -j4 --target ControlSampleCropWindowTest`
  EXIT=0 (build-red1.log); `ctest -R '^ControlSampleCropWindowTest$' --output-on-failure`
  (from build/tests) EXIT=8, FAIL `cropped.ok` actual 1 at
  ControlSampleCropWindowTest.cpp:199 (test-red1.log).
- GREEN (fix applied): `cmake --build build -j4 --target zene ControlSampleCropWindowTest`
  EXIT=0 (build-green1.log); ctest EXIT=0, 1/1 passed (test-green1.log).
- Proof (procedure 4b): `git diff -- src/core/ControlCommandsSampleTools.cpp > fix.patch`
  EXIT=0; `git apply -R fix.patch` EXIT=0; rebuild EXIT=0 (build-red2.log); ctest EXIT=8
  (test-red2.log, same :199 failure). `git apply fix.patch` EXIT=0; rebuild EXIT=0
  (build-green2.log); ctest EXIT=0 (test-green2.log).
- Family: first `ctest -R 'ControlSample|AudioAutomationTools|SampleEditor|ControlWarp|AudioAnalysis'`
  EXIT=8 with 11 "Not Run" (executables never built in this tree; test-family1.log);
  built those 11 targets (build-family1.log EXIT=0) and reran: EXIT=0, 12/12 passed
  (test-family2.log).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
  EXIT=0, RESULT: PASS (gates.log).

## Self-check

- Red/green: red EXIT=8 twice (initial RED test-red1.log and patch-revert proof
  test-red2.log), green EXIT=0 (test-green1.log, test-green2.log). Family 12/12 EXIT=0
  (test-family2.log); the first family EXIT=8 was unbuilt executables only, documented
  above, not a product failure.
- Deterministic: fixed-size generated tone, synchronous ControlRegistry calls, no
  wall-clock, sleeps, threads or races. No skip added anywhere.
- Complete/sibling: every source-frame cropping path checked above; only `sample.crop`
  had the `>`/`>=` error. `sample.edit_range` crop already refused all markers; the
  timeline `range.crop` never re-bases frames.
- Collateral: no saved-data or format change; only a new Refused for one previously
  accepted (and strand-producing) case. Clips without markers, and markers strictly
  inside the window, crop exactly as before (the inside-marker half of the test proves
  it). Old projects load identically - no load path changed.
- Realtime/undo: `crop()` is a control-thread command handler; the change is a comparison
  constant. The refusal path allocates nothing new and pushes no undo step; the accepted
  path is byte-for-byte the old swapIn. No command added (ControlCommandsSnapshot
  canary untouched).
- Gates: feature_check RESULT: PASS, EXIT=0 (gates.log); no new function, test file
  174 -> 216 lines (under 500), product file unchanged in length class.
- submit_check (ran on the committed tree): `python3 .../submit_check.py <worktree>
  new-p20-11-port` EXIT=0, RESULT: PASS - submit (submit-check1.log): commits on the
  branch, working tree clean, report present, test file changed, gates pass. Its six ASK
  items are answered here:
  1. Red/green exits: RED EXIT=8 (test-red1.log; and again EXIT=8 with the fix
     reverse-applied, test-red2.log), GREEN EXIT=0 (test-green1.log, test-green2.log).
     Commands recorded under "Commands" above, copied from the logs.
  2. Deterministic: synchronous ControlRegistry calls on a `sample.generate`d tone clip
     (fixed 440 Hz, fixed length 480 ticks); marker frames are the injected values
     (size/2 = sourceOut refused, size/2-1 accepted). No wall-clock, sleeps, threads or
     races; no skip anywhere in the new slot.
  3. At the cause and complete: the cause is the `>` at
     `src/core/ControlCommandsSampleTools.cpp:92`; every caller/sibling of the crop
     behaviour was checked (see "Siblings checked" above).
  4. No collateral damage: no file format, save or load path changed, so old projects
     load identically; the only new refusal is the previously-stranding case. Legitimate
     callers are unaffected: no-marker crops and inside-window-marker crops still apply
     (proven by the existing slots and the inside half of the new slot).
  5. ALREADY-FIXED/FALSE-POSITIVE: not applicable - verdict is FIXED (REAL).
  6. Sibling commands in the files changed (`ControlCommandsSampleTools.cpp` registers
     sample.crop, sample.make_unique, clip.speed, clip.fade_curve; the other sample
     command files were read for the same pattern):
     - sample.crop: the fix itself - marker at sourceOut now Refused; everything else
       unchanged.
     - sample.make_unique (same file): whole-source swap [0, size), window kept; no frame
       dropped, exclusive-end case cannot arise. Not affected.
     - clip.speed / clip.fade_curve (same file): write/read clip edits, never touch the
       source buffer or window. Not affected.
     - sample.edit_range (ControlCommandsSampleRange.cpp): crop refuses with ANY marker;
       delete/reverse use correct half-open bounds (see Siblings checked). Consistent.
     - sample.amplify / sample.normalize / sample.fade (ControlCommandsSampleEdit.cpp):
       in-place frame-for-frame bakes; each frame's audio stays at its frame, so no
       marker is stranded. Not affected.
     - sample.reverse (ControlCommandsSampleEdit.cpp:287): refuses whenever the clip has
       any marker (whole source) - already the strict sibling behaviour. Not affected.
     - sample.generate (ControlCommandsSample.cpp:202): creates fresh audio; no window,
       no markers involved. Not affected.
     - sample.spectrogram: read-only analysis (returns band energies), writes nothing.
       Not affected.
     - sample.split_stereo (ControlCommandsSampleStereo.cpp:233): channel split keeps
       frame count and frames in place. Not affected.
- Unverified: none for the fix itself. No GUI file changed (`src/gui` untouched), so no
  screenshot; no Song/Record/Undo/Transport/Take/AudioEngine file changed, so no
  state-sequence artifact. Headless QtTest only; the GUI Sample Editor "Crop" button
  drives this same command (the command is the product path).

## Other findings

- None in scope. (`makeUnique`'s whole-source swap and `clip.process`'s marker handling
  were read during the sibling check and left untouched - they do not exhibit the
  exclusive-end pattern.)
