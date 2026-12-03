FALSE-POSITIVE

# Cluster gui-1202-session-b-split-to-stems-quality-menu-d--4a2f1a27cf19 - the imported stereo loop does paint its waveform

## Decision: not a defect on this branch, and no product change is made

The sweep check `b-split-to-stems-quality-menu: D-WAV` ("imported clip has no waveform ... blocker if no
waveform") observed "a solid blue region with no discernible waveform" on the clip the session had imported.
Measured on the pixels of that very run, and again on a fresh import of the same fixture on this branch, the clip
paints a waveform band whose height follows the audio: 19 rows at the start of the clip, tapering to 13 rows at
its end. The clip was never in the "empty sample" state the finding's root cause describes: a clip with no audio
paints **no** band at all, and that is what the same measurement shows for a blank sample clip next to it in the
same window (0 of 13 sampled columns).

Two things combined to make that band read as a blank clip:

* the loop's own shape - a loud, sustained stereo loop fills most of the 27-row wave rect, so its waveform is a
  filled band, not a wiggle. `SampleThumbnail::visualize` draws one vertical line per pixel column from the
  buffer's peak range (`src/gui/SampleThumbnail.cpp:184-186`), so a sustained signal legitimately fills the
  column;
* the ink/body palette - the band is the clip's pen colour at partial alpha over a bright blue body, so its
  interior reads as one blue block at 100 % zoom (contrast 4.30:1 unselected, 3.60:1 selected, above the 3:1
  bar this file already holds itself to at `src/gui/clips/SampleClipView.cpp:606-609`).

The same conclusion, with the same measurement method, was reached for the twin check
`c-sample-track-insert-test-signal: D-WAV` in `docs/qwen-fixes-2026-10/cluster-gui-1129-session-c-sample-track-insert-test-signa-34b5e30a245f.md`
(FALSE-POSITIVE): a constant/sustained signal draws a solid band, and a band is not a blank clip.

## Evidence 1 - the sweep's own screenshot holds the drawn waveform

`/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-60/chunk-07/shot-100.png`, the clip the
finding names (x 540-688, y 404-434 - 149 px wide, i.e. the 224-tick import at 128 px/bar), counted in the
waveform's own ink colour `#1a2c42` between the clip's borders (`logs/measure-dwav.log`, EXIT 0):

```
shot-100.png box x=540..688 y=404..434 band=#1a2c42
  x=553 band_rows=6 (y 414..429)
  x=577 band_rows=19 (y 410..428)
  x=601 band_rows=9 (y 411..427)
  x=625 band_rows=15 (y 412..426)
  x=661 band_rows=13 (y 413..425)
  x=685 band_rows=13 (y 413..425)
  band rows: min=0 max=19 drawn_columns=12/13
```

The band starts 19 rows tall, steps down to 13 and sits centred on the clip's middle: that is the loop's
decaying envelope, drawn by the clip. The same crop, magnified, is `logs/evidence/sweep-shot-100-clip.png`: the
clip shows the name "stereo-loop", a filled waveform band that tapers in steps, the 0 dB clip-gain line and the
two fade handles - not a blank body.

## Evidence 2 - a fresh import of the same fixture on this branch draws the same band

`clip.import_file` of the fixture in a new project on the current `build/zene` (`logs/probe-2.log`, EXIT 0;
screenshot `logs/evidence/both.png`, driven through the control socket's `window.screenshot`):

* the import answered `{"clip": "clip-10", "kind": "audio", "length": 224, ...}` - audio, not a refusal, so the
  clip holds the decoded buffer;
* the imported clip measured in that screenshot: band rows 22 -> 12 across the clip (`x=583` y 376-398 ... `x=763`
  y 381-393, 13/13 columns drawn);
* a **blank** sample clip (`clip.add`, the same call a press on an empty part of a sample track makes) in the
  same window, same zoom: `band rows: min=0 max=0 drawn_columns=0/13`.

So an empty sample is *not* painted like the clip the sweep complained about: the empty one has no band, no name
and the tooltip "Double-click to open sample" (`src/gui/clips/SampleClipView.cpp:104-108`), while the imported
one has both the band and its name.

## Evidence 3 - the code the finding names does what it should

* `src/gui/clips/SampleClipView.cpp:657` - the waveform block runs for every clip that has frames
  (`if (sample.sampleSize() > 0)`), and `:670` draws it through `m_sampleThumbnail.visualize` (or the warped map
  when the clip has warp markers). Neither is skipped for an imported clip; my measurement above is this code
  running on the real binary.
* `src/gui/clips/SampleClipView.cpp:604-625` - the body fill is unconditional, which is the finding's second
  premise. It is the clip's own body: a clip with no audio is a legitimate object (a drop target made by a press
  on a sample track, `clip.add`, and the take-lane shell `SampleClip::addHistoryLane` installs,
  `src/core/SampleClip.cpp:441-445`), and it is distinguished from a clip that has audio by the missing band, the
  missing name and the tooltip. That is the intended contract, not a defect.
* `src/core/ControlCommandsClipImportFile.cpp:245-251` - the import the sweep ran refuses audio that cannot be
  decoded *before* it creates a clip, so a failed import cannot leave an empty clip behind. Combined with
  Evidence 1 (the observed clip had a band), the finding's root cause - `setSampleFile` accepting
  `SampleBuffer::fromFile`'s empty-buffer result - is not what produced the observed screenshot.

## Commands run (EXIT codes copied from the logs)

| Command | EXIT |
| --- | --- |
| `QT_QPA_PLATFORM=offscreen timeout 280 python3 <logs>/drive_dwav_probe.py build/zene <fixtures>/stereo-loop.wav <logs>/evidence > <logs>/probe-1.log 2>&1` | 1 (my probe's own measurement helper raised `TypeError` after the import and the screenshot had been taken; the product did nothing wrong. Replaced by probe-2/probe-3 below) |
| `QT_QPA_PLATFORM=offscreen timeout 280 python3 <logs>/drive_dwav_probe2.py build/zene <fixtures>/stereo-loop.wav <logs>/evidence > <logs>/probe-2.log 2>&1` | 0 |
| `QT_QPA_PLATFORM=offscreen timeout 280 python3 <logs>/drive_dwav_probe3.py build/zene <fixtures>/stereo-loop.wav <logs>/evidence > <logs>/probe-3.log 2>&1` | 0 |
| `python3 <logs>/measure_dwav.py evidence/both.png 582 766 372 402 1a2c42 evidence/both.png 900 1055 372 402 1a2c42 <sweep>/chunk-07/shot-100.png 540 688 404 434 1a2c42 > <logs>/measure-dwav.log 2>&1` | 0 |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > <logs>/gate-feature-check.log 2>&1` | 0 (`RESULT: PASS`, 0 changed files) |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1202-session-b-split-to-stems-quality-menu-d--4a2f1a27cf19 > <logs>/submit-check-1.log 2>&1` | 1 (before the report existed: "report ... missing" and the items that follow from it) |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1202-session-b-split-to-stems-quality-menu-d--4a2f1a27cf19 > <logs>/submit-check-2.log 2>&1` | 0 (`RESULT: PASS - submit`; every item PASS) |

`<logs>` is `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-b-split-to-stems-quality-menu-d--4a2f1a27cf19.r1/logs`,
`<fixtures>` is `/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-60/fixtures`,
`<sweep>` is `/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-60`, `<worktree>` is
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1202-session-b-split-to-stems-quality-menu-d--4a2f1a27cf19`.

No product file was changed, so there is no regression test to add: the verdict is carried by the measurement of
the observed pixels and by the code above. Nothing was built, because nothing changed; `feature_check.py` reports
`0 changed files` and `PASS`.

## Other findings (not fixed here - outside this finding's scope)

1. **A `samplefile` drop on a clip silently accepts a failed decode.** `src/gui/clips/SampleClipView.cpp:191-199`
   hands the dropped path straight to `SampleClip::setSampleFile`, and `src/core/SampleClip.cpp:496-508` stores
   `Sample(Buffer::fromFile(sf))` whatever it returns: a file no decoder reads replaces the clip's audio with an
   empty buffer, keeps the old length and reports nothing. The double-click path next door already refuses the
   empty result (`src/gui/clips/SampleClipView.cpp:562-566`), as does `clip.import_file`
   (`src/core/ControlCommandsClipImportFile.cpp:245-251`), and `src/gui/FileBrowser.cpp:1109` has the same shape
   as the drop. Worth a finding of its own ("a failed decode replaces a clip's audio with no message"); it is not
   the paint defect this finding reported.
2. **The clip name is drawn over the waveform band.** The label is painted at the clip's top rows
   (`paintTextLabel`, `src/gui/clips/SampleClipView.cpp:681-682`) in the near-black text colour, and a loud clip's
   band reaches those rows: in `logs/evidence/sweep-shot-100-clip.png` the first letter of "stereo-loop" sits under
   the fade handle. Cosmetic (the flip's "ugly" level, not its blocker).

## Self-check

* **`The regression test FAILS with your product change reverted and PASSES with it (exit codes).`** There is no
  product change and therefore no regression test: the verdict is FALSE-POSITIVE. `git diff` against the base is
  empty for `src/`, `include/` and `plugins/` (`feature_check.py`: `0 changed files`). The evidence is a
  measurement of the observed pixels (`measure-dwav.log`, EXIT 0) and the code paths cited above.
* **`The test is deterministic: no wall-clock timing, sleeps or races.`** No test was added. The measurement is a
  pure function of two saved PNGs (the sweep's capture and mine); the driver
  (`logs/drive_dwav_probe2.py`) starts the real binary, waits for its control socket with the shared harness's
  bounded readiness poll, and takes one `window.screenshot`; no timing assumption enters the result. The pixel
  counts in `measure-dwav.log` are reproducible byte for byte from the stored images.
* **`The fix is at the cause and complete: every caller and sibling of what you changed was checked.`** Nothing
  was changed. For completeness, the callers the finding's root cause would touch were checked: the import
  (`clip.import_file`) refuses undecodable audio before creating a clip
  (`src/core/ControlCommandsClipImportFile.cpp:245-251`); the double-click handler refuses the empty decode
  (`src/gui/clips/SampleClipView.cpp:562-566`); the drop and the file browser do not
  (`src/gui/clips/SampleClipView.cpp:191-199`, `src/gui/FileBrowser.cpp:1109`) - reported as Other finding 1
  rather than changed here.
* **`No collateral damage: old projects and saved data still load as before.`** No file changed, so nothing about
  loading, saving or rendering can move. The take-lane shell that *does* hold an empty buffer
  (`src/core/SampleClip.cpp:441-445`) still paints as before, which is also what the blank-clip measurement in
  Evidence 2 records.
* **`If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
  it.`** `src/gui/clips/SampleClipView.cpp:657` and `:670` (the waveform is drawn for every clip with frames),
  `src/gui/SampleThumbnail.cpp:184-186` (one line per column from the buffer's peaks, so a sustained loop fills the
  band), `src/core/SampleClip.cpp:441-445` (an empty buffer is the take-lane shell, deliberately installed and
  deliberately painted as a body), `src/gui/clips/SampleClipView.cpp:104-108` (an empty clip is distinguished by
  its tooltip, and by the missing name and band). The observed screenshot itself, measured in Evidence 1, holds
  the drawn band.
