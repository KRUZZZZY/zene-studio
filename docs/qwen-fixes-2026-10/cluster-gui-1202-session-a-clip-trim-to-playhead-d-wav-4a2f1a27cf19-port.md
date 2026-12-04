FIXED

# Cluster gui-1202-session-a-clip-trim-to-playhead-d-wav-4a2f1a27cf19-port — sample clip names use dark ink on blue fills

**Port, round 3.** The accepted fix for this finding lives on
`bugs/qwen-gui-1202-session-b-split-to-stems-quality-menu-d--4a2f1a27cf19` (commits `5c1b04f204`, `3e0af8ea06`,
`8e922bd40b`, carried by `050/m0-train-63`); it is not on this line, so it was re-applied by hand (no merge, no
cherry-pick, no rebase). Round 2 fixed the reported contrast and passed red/green, but the review then sent back a
regression in that fix: **when the two fade handles meet, the whole clip name disappeared** although the clip had
ample room. Round 3 fixes that and keeps the reported contrast fix.

## Verdict: REAL, and the review's regression was REAL too

The ink the theme gives a clip is `@textOnAccent` — `#0a0b0d` on the dark palette
(`src/gui/shell/DesignTokens.cpp:123`, `data/themes/zene/zene.qss:741`) — and the declared pair is
`{"clip name on a sample clip", p.textOnAccent, p.clipSample, 4.5}` (`src/gui/shell/DesignTokens.cpp:375`). The
colour is intended; what was wrong is what it landed on:

- `ClipView::paintTextLabel` fills the label's backing with `textBackgroundColor()` (`src/gui/clips/ClipView.cpp:635`)
  and letters it with `textColor()` (`:640`); the zene theme makes that backing **transparent**
  (`qproperty-textBackgroundColor: @base/0`, `data/themes/zene/zene.qss:742`), so the letters went straight onto the
  clip's waveform band, 4 px from the left edge (`ClipView.cpp:625`) — where the fade-in handle's 7 x 7 square is
  (`src/gui/clips/SampleClipOverlays.cpp:305`).
- Measured in round 2 on the real binary (`…r2/logs/measure-before.log`): the name `#0a0b0d` on the band `#1a2c42`
  = **1.39:1**, first letter behind the handle.
- **The review's regression (round 3):** round 2's `labelPlateRect` only ever used the interval BETWEEN the two
  handles (`src/gui/clips/SampleClipView.cpp` at `33a4b0482c`), and returned an empty rect when that interval was
  narrower than a name. `fade_in + fade_out == clip length` is a valid clip — `checkFadesFit` refuses only a pair
  that does not fit end to end (`src/core/ControlCommandsClipEdits.cpp:252-260`) — and a drag stops at the other
  handle, so the handles can legitimately meet. The name then vanished on a clip with hundreds of pixels free
  beside the pair.

## The fix

| file | what |
|---|---|
| `src/gui/clips/SampleClipOverlays.cpp:289` | `fadeHandleRect()` — the one square a fade handle is painted in and taken in; `paintFades` draws through it (`:305`). |
| `include/SampleClipOverlays.h:63`, `:118` | `FadeShadeAlpha` (the one definition of the wash `paintRamp` lays over what is under a fade, used at `SampleClipOverlays.cpp:94`) and the `fadeHandleRect` declaration. |
| `src/gui/clips/SampleClipView.cpp:152` | `labelPlateRect()` — **the candidate search**: the room BETWEEN the handles first (round 2's placement, so every clip that draws a name today is unchanged); when that is narrower than `LabelMinWidth` (24 px), the wider of the two intervals beside the pair, ties to the right (clear of the gain handle at the clip's left edge); the name is suppressed only when no interval reaches 24 px. `labelStrip` (`:134`) trims each candidate by `LabelHandleGap` and clamps it to the body inside the borders. |
| `src/gui/clips/SampleClipView.cpp:114` | `labelPlateColour()` — unchanged for the between-handles placement; it now takes `underFade`, so a plate that lies **in a fade's own region** is chosen for the colour it will be SEEN as: `shadedByFade` (`:100`) applies `FadeShadeAlpha` of the ink over it before the AA test. Without that the fallback plate measured **4.21:1** (`#3d76b9`, the body washed by the fade shade) instead of the theme's 4.5 bar. |
| `src/gui/clips/SampleClipView.cpp:335`, `:360` (`:831`, `:841` in `paintEvent`) | `clipNameLayout()` reports `underFade` (`:357`); `paintNamePlate()` passes it to the colour. The plate is still filled over the waveform BEFORE the overlays and the letters drawn after them, and the two call sites are unchanged. |
| `include/SampleClipView.h:127-129` | the three private members; the comment now states the fallback and why such a plate's colour is chosen for the shade. |

Other clip kinds are untouched: `ClipView::paintTextLabel` still serves `MidiClipView.cpp:993`,
`AutomationClipView.cpp:400`, `PatternClipView.cpp:221`.

**Deviation, recorded on purpose.** `5c1b04f204` (and its regression `8e922bd40b`) carry exactly the single-interval
rule the review found: `labelPlateRect` there is "from just right of the fade-in handle to just left of the fade-out
one" and returns an empty rect otherwise. I keep that as the *preferred* placement so the accepted behaviour is
unchanged, and add the outer-interval fallback the review asked for. The review's checkpoint also said to keep
`labelPlateColour` and the paint order — both kept; the one addition is the `underFade` input, because the fallback
plate necessarily lies inside a fade region and `paintRamp` paints its 20 % ink wash over it. That is measured, not
assumed: the first GREEN attempt with the fallback alone failed the AA assertion at **4.21:1**
(`logs/v1-4b-test-without-fix.log`: "the name's plate #3d76b9 reaches only 4.21:1 against the ink #0a0b0d").

## Regression tests

`tests/src/gui/SampleClipContextMenuTest.cpp` — the existing sample-clip GUI test (a fork source already registered,
`tests/fork-sources.txt:3270`). Both slots render a real `SampleTrack`/`SampleClip` holding a constant 16-bit WAV and
measure the drawn pixels; the sample is injected by the test and the view rendered synchronously with
`QWidget::render`, so there is no timer, sleep, thread or wall clock.

| slot | state | what it holds |
|---|---|---|
| `aSelectedClipsNameStaysLegibleOverItsWaveform` (`:439`, round 2) | the clip selected, default (zero) fades | no letter stroke at or left of the fade-in handle; the plate between the handles >= 4.5:1 against the ink; letters on the plate |
| `aMetFadeHandlesNameIsStillDrawnClearOfThem` (`:539`, round 3) | a wide clip whose two fades exactly fill it, so the handles **meet** (`clip.set_fade` `fade_in: 96, fade_out: 96` over a 192-tick clip) | a name is drawn in one of the two intervals beside the pair (letter stems, `probeStrip:356` — a fade ramp is one thin line and never makes a six-row stem); that plate reaches 4.5:1 against the ink; and the plate's own columns (`plateSpan:367`) lie clear of both handle squares |

Round-3 red/green, this run (`logs/4b-steps.log`, `logs/4b-test-without-fix.log`, `logs/4b-test-with-fix.log`):

```
git diff -- <4 product files> > logs/fix.patch                    EXIT=0  (193 lines, product only)
git apply -R logs/fix.patch                                       EXIT=0
cmake --build build --target SampleClipContextMenuTest -j4        EXIT=0
./SampleClipContextMenuTest aMetFadeHandlesNameIsStillDrawnClearOfThem aSelectedClipsNameStaysLegibleOverItsWaveform
                                                                  EXIT=1
  FAIL!  'shown.stems >= 2' returned FALSE. (the name is drawn nowhere on a wide clip whose fade handles meet
         (left strip 2..75: 1 stems, right strip 83..157: 0 stems))
git apply logs/fix.patch                                          EXIT=0
cmake --build build --target SampleClipContextMenuTest -j4        EXIT=0
./SampleClipContextMenuTest <the same two slots>                  EXIT=0   (4 passed, 0 failed)
cmake --build build --target zene -j4                             EXIT=0
```

The round-2 regression's own red/green (default fades, selected clip) is in
`…r2/logs/4b-steps.log`: without the product patch the run exits **1**, with it **0**; it still passes in this run
(`logs/4b-test-with-fix.log`), and its state is unchanged by round 3 (below).

## Test matrix

| path | how it is covered |
|---|---|
| normal: a named clip with a loud waveform, zero fades | driven screenshot: plate `#4a90e2`, 5.98:1, name right of the handle (`logs/evidence/default-fade-after-crop.png`) — byte-identical plate colour to round 2 |
| the reported contrast state: selected clip | `aSelectedClipsNameStaysLegibleOverItsWaveform` (GREEN, exit 0) |
| **the review's state: the two handles meet on a wide clip** | `aMetFadeHandlesNameIsStillDrawnClearOfThem` (RED exit 1, GREEN exit 0) and the driven screenshot `logs/evidence/met-fade-after-crop.png` |
| the plate must be legible *in* a fade region | the same test's 4.5:1 assertion; the pre-compensation failure at 4.21:1 is kept in `logs/v1-4b-test-without-fix.log` |
| no sample file (no name) | `clipNameLayout` returns before drawing anything (`SampleClipView.cpp:341`); reasoned from the code, not separately tested |
| narrower than a name in every interval | `labelStrip` returns an empty rect below 24 px (`:134-145`), and the name is then suppressed; reasoned from the code, not separately tested |
| muted clip (a darker body) | `labelPlateColour` walks the body away from the ink until the 4.5:1 bar; reasoned from the code, not separately tested |
| audio thread | none: `paintEvent`, the plate and the overlay painters are GUI-side; no render, play-handle or mixer code touched |
| supported platforms | Qt 5.15 / Qt 6 and MSVC: `QFontMetrics`, `QColor::lighter/darker/lightness`, `QPair`, `std::min/max` only — no Qt-6-only API (`horizontalAdvance` is already used at `ClipView.cpp:635`) |

## Commands and exit codes

Log folder this run: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-a-clip-trim-to-playhead-d-wav-4a2f1a27cf19-port.r3/logs`.

| step | command | exit | log |
|---|---|---|---|
| RED build | `cmake --build build --target SampleClipContextMenuTest -j4` | **0** | `build-1-red.log` |
| RED test (before any round-3 product change) | `cd build/tests && ./SampleClipContextMenuTest aMetFadeHandlesNameIsStillDrawnClearOfThem` | **1** | `test-1-red.log` |
| GREEN build (fallback only) | the same target | **0** | `build-2-green.log` |
| GREEN test (fallback only) | the same slot | **1** — the fallback plate measured 4.21:1 | `test-2-green.log` |
| plate colour chosen for the fade shade | build + the same slot | build **0**, test **0** | `build-4-green2.log`, `test-4-green2.log` |
| letter-stem probe tightened | build + both slots | build **0**, test **0** (4 passed) | `build-5-green3.log`, `test-5-green3.log` |
| 4b cycle (final) | `bash logs/proof-4b.sh` | diff 0, apply -R 0, build 0, **test 1**, apply 0, build 0, **test 0**, zene 0 | `4b-steps.log` |
| the family, with the fix | `cd build/tests && ctest -R '^(SampleClipContextMenuTest\|ClipWaveformEditTest\|TrackGripContrastTest\|DesignTokensTest\|ThemeContrastTest\|ClipEditsMenuTest\|SampleClipWarpEditTest\|SampleClipWarpRefusalTest)$' --output-on-failure` | **0** (8/8) | `test-7-family-final.log` |
| drive the met-handles state in the real binary | `QT_QPA_PLATFORM=offscreen python3 logs/drive_met_fade.py build/zene logs/evidence/tone-440.wav logs/evidence/met-fade-after.png 400` | **0** | `drive-met-after.log` (`clip.set_fade` replied `fade_in 112, fade_out 112` over a 224-tick clip) |
| drive the default-fade state (unchanged check) | `QT_QPA_PLATFORM=offscreen python3 logs/drive_default_name.py build/zene logs/evidence/tone-440.wav logs/evidence/default-fade-after.png` | **0** | `drive-default-after.log` |
| measure both screenshots | `python3 logs/measure_name_shot.py …` (crops + contrast table) | **0** | `measure-met-after.log`, `measure-default-after.log` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** (`RESULT: PASS`, all eight rows PASS) | `gates-1.log` |

Screenshots (sha256 in `logs/sha256.log`): `evidence/met-fade-after.png`
`b53cc74644ba28bf48323820a6a96733bcc7cb23de051f4c5515d948eaf3e964`, `met-fade-after-crop.png`
`0c9154185b5f2eb76dd37e1620dc9f64a61fdbc6e3b40c4201b659db53cd7636`, `default-fade-after.png`
`c114b91e48542f98abf4371ceadfbd2206ec53c0c60ad241e94bba21bab2e09a`, `default-fade-after-crop.png`
`53ed338cba63021cc9011e5261f25822849b9cc01ff7e7e8392b0d7797dc1141`. I opened both crops: the met-handles one
shows the two handle squares meeting at the top, the clip's two fade ramps crossing there, and `tone-440` on its own
lighter plate right of the pair; the default one is the round-2 picture unchanged (name on the `#4a90e2` plate).

## Registration, undo, realtime, project data

- `tests/upstream-modifications.txt` gains one line each for the inherited `src/gui/clips/SampleClipView.cpp` and
  `include/SampleClipView.h` (plus the round-2 lines); `include/SampleClipOverlays.h` and
  `src/gui/clips/SampleClipOverlays.cpp` are fork sources already in `tests/fork-sources.txt:1419` / `:2526`, and the
  test file is already registered (`:3270`). No new file.
- No command id, argument, result field or reversibility class changed: no `ControlCommandsSnapshot` canary moves,
  and undo is untouched (a paint change writes nothing).
- Nothing on the audio thread: `paintEvent`, `labelPlateColour`, `shadedByFade` and the overlay painters are GUI-side
  only. No allocation, lock, wait or log was added to render code.
- Old projects load exactly as before: no reader, writer or project field changed. A clip's saved colour, fades,
  mute and name are read exactly as before; only what the label *looks* like changed, and only where it previously
  drew nothing or drew under a handle.

## Round 4 re-verification

The round-3 review point (met fade handles suppress the name) is already addressed on this branch by `80c9a49703`
(`labelPlateRect` candidate search, `SampleClipView.cpp:152`; the comment now describes the fallback, `:144-151`;
the deviation from `5c1b04f204` is recorded above) and `be52799fe7` (test builds without the product change).
Round 4 changed no product code; it re-ran the proof from a fresh log folder
(`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-a-clip-trim-to-playhead-d-wav-4a2f1a27cf19-port.r4/logs`):

```
bash logs/proof-4b.sh   (fix.patch = git diff 33a4b0482c HEAD, 4 product files, 193 lines)
git-diff 0, git-apply-reverse 0, build-without-fix 0, test-without-fix 1, git-apply 0, build-with-fix 0,
test-with-fix 0, build-zene 0
RED : FAIL! aMetFadeHandlesNameIsStillDrawnClearOfThem 'shown.stems >= 2' ... (left strip 2..75: 1 stems,
      right strip 83..157: 0 stems)   Totals: 3 passed, 1 failed
GREEN: Totals: 4 passed, 0 failed
ctest -R <8-test clip/contrast family> (test-family.log)          EXIT=0  100% passed out of 8
python3 feature_check.py <worktree> (gates-1.log)                  EXIT=0  RESULT: PASS
drive_met_fade.py / drive_default_name.py (real binary)            EXIT=0 / 0
```

Screenshots (`logs/evidence`, sha256 in `logs/sha256.log`): `met-fade-after.png`
`4f16687f4b1e747a81d100060491dd47275ac22efd0e4f88ef7595000d8aff90`, `met-fade-after-crop.png`
`0c9154185b5f2eb76dd37e1620dc9f64a61fdbc6e3b40c4201b659db53cd7636` (I opened it: the two handle squares meet at
the top, `tone-440` sits on its own lighter plate right of the pair), `default-fade-after.png`
`8103ea62e33371ef7df95d2bca22468fdc4c2647be1e777a91c6b6532a423697`.

Delegation: Haiku ran proof-4b.sh, the family ctest and the gates and reported exit codes; I checked the logs'
step file and the screenshots myself.

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   `logs/4b-steps.log`: `git apply -R` exit 0, rebuild exit 0, run exit **1** (`FAIL! 'shown.stems >= 2' ... the name
   is drawn nowhere on a wide clip whose fade handles meet`, `logs/4b-test-without-fix.log`); `git apply` exit 0,
   rebuild exit 0, run exit **0** (`4 passed`, `logs/4b-test-with-fix.log`). `logs/fix.patch` is the four round-3
   product files only (193 lines, no test). The round-2 default-fade regression's own revert/restore cycle is in
   `…r2/logs/4b-steps.log` (exit 1 without, 0 with) and it still passes here.
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** The WAV is written by the test
   (`writeConstantWave`), the clip's source is installed with `SampleClip::setSampleFile`, the fade pair is set
   through the registered `clip.set_fade` command, and the view is rendered synchronously with `QWidget::render`.
   There is no `QTest::qWait`, `sleep`, timer or thread; the test reads only the image it rendered.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked."**
   `labelPlateRect` keeps the between-handles placement as its first answer, so the states that drew before draw
   the same; the fallback reuses the same `fadeHandleRect` geometry `paintFades` draws and `fadeHandleAt` takes, so
   the layout and the hit boxes cannot disagree. `FadeShadeAlpha` is now the single definition of the wash
   (`paintRamp` and `shadedByFade`), so the plate's compensation cannot drift from the paint. The other three clip
   views still use `ClipView::paintTextLabel` untouched. The driven default-fade state is unchanged
   (`#4a90e2` plate, 5.98:1). This is a deliberate, recorded deviation from `5c1b04f204` (single interval only) and
   from the checkpoint's `labelPlateColour` (it gains the `underFade` input) — reasons and the 4.21:1 measurement
   above.
4. **"No collateral damage: old projects and saved data still load as before; any limit or check you added does not
   hit other callers."** No reader, writer, project field, command, schema or undo step changed. `LabelMinWidth` is a
   local paint threshold, not a project limit. The eight clip/contrast tests pass (`test-7-family-final.log`, 8/8,
   exit 0), including `TrackGripContrastTest`, `DesignTokensTest` and `ThemeContrastTest`, which measure the same
   clip body and theme; the round-2 default-fade image and its plate colour are unchanged.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract."** Not
   applicable — the verdict is FIXED. The accepted fix (`5c1b04f204`) is not an ancestor of this line, and the
   review's regression is reproduced by `aMetFadeHandlesNameIsStillDrawnClearOfThem` (RED exit 1).

## Other findings

- A **muted** sample clip still dims its body by 150 (`SampleClipView.cpp:733`); the name's plate adapts to it, but
  the waveform keeps the deliberately dead muted look. Intended, left alone.
- The `clip.select` control command sets control-surface state, not the arranger's selected body, so the driven
  screenshot cannot show the selected body the original finding was captured in; the round-2 regression measures
  that state from the real widget's pixels instead.
- The review noted that "the earlier review file specified in the request was absent". I did not find such a file in
  this worktree, the run folder or the log folder, so its points could not be answered; the regression it described
  was reproduced from the review text and is fixed and tested here.
