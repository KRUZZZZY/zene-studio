FIXED

# cluster new-p14-306 — BUG 9: "Render test can pass without rendering a session clip"

`tests/src/core/SessionSchedulerRenderTest.cpp` (historically line 163)

## Verdict and why

REAL — as a defect in the TEST, not in the product. Measured both halves this session:

1. **The product renders a launched session cell's audio through the export path.**
   `Song::processNextBuffer()` asks the scheduler what the column plays
   (`src/core/Song.cpp:678-679`), skips the arrangement track while a session slot owns it
   (`src/core/Song.cpp:666-686`) and renders the published content; an AUDIO cell's clip is
   published by `publishSessionCell()` (`src/core/SessionPlayback.cpp:204-226`) and played by
   `SessionCellPlayHandle::play()` (`src/core/SessionAudioCells.cpp:109-140`), whose handle a
   sample track's column gets from `sessionaudio::prepare()` (`src/core/SessionAudioCells.cpp:241`).
   My new case measures the cell's own deterministic audio **at frame 0** of the launched export.

2. **The old assertion could pass with session clip rendering broken — measured, not argued.**
   With `SessionCellPlayHandle::play()` made to render silence (the exact failure mode the
   finding describes; a temporary probe patch, logged as `logs/fix.patch`), the pre-existing
   case `launchedClipChangesTheRender()` still PASSED (`AB_EVIDENCE launched-trigger
   sha256=6b07c10591fdc9adedc0155b2e6854a5fde939e29f924971b0256f37d4e9b328`), and the new case's
   launched render — a cell that DOES hold audio — produced the very same bytes
   (`launched-cell-audio sha256=6b07c105…b328`) and failed with `first_frame=-1`: the render of
   a cell with audio was indistinguishable from the render of a cell with nothing to play.
   That is the finding's claim reproduced in one binary, `logs/test-red-direct.log`. The state is not hypothetical either: the sibling test
   `SessionPlaybackRenderTest::aColumnTakenOverByAnEmptyCellStaysSilent()`
   (`tests/src/core/SessionPlaybackRenderTest.cpp:243`) proves that a take-over with nothing to
   play is silent — which is exactly what "before != after" can be measuring.

The fix is in the test: the fixture can now give the launched cell audio of its own, and the new
case asserts that this audio is IN the render instead of only that the render changed.

## Round 2 — the send-back: Qt 5 `std::min` in `pcmData` (fixed)

**Blocker.** The WAV helper built `std::min( declared, wav.size() - ( at + 8 ) )` with `declared`
a `qsizetype` and, on Qt 5, `QByteArray::size()` an `int` (Qt 5.15.19 headers:
`/usr/include/qt/QtCore/qbytearray.h:198` `inline int size() const;`, `qglobal.h:263`
`typedef ptrdiff_t qsizetype;`), so template argument deduction failed and the test could not
compile there. The QA commit already on the branch (`96c0529b77`, "fix Qt 5 byte array size
types") cast the second argument to `qsizetype`: that compiles, but it hands Qt 5's
`QByteArray mid(int index, int len)` (`qbytearray.h:249`) a `long long` — a narrowing conversion.

**Fix at the cause.** Take the width from `QByteArray::size()` itself, so on each Qt version both
`std::min` arguments — and both `mid()` arguments — are that version's own type
(`tests/src/core/SessionSchedulerRenderTest.cpp:153-155`):

```cpp
const auto declared = static_cast<decltype( wav.size() )>( qFromLittleEndian<quint32>( bytes ) );
const auto available = wav.size() - ( at + 8 );
return wav.mid( at + 8, std::min( declared, available ) );
```

Qt 5: `int`/`int`. Qt 6: `qsizetype`/`qsizetype`.

Its only caller is `leftSigns()` (`:160`), and it returns the same bytes on either version — the
length is `std::min` of the declared chunk length and the bytes actually present — so the render
measurement and every assertion above are unchanged.

**Qt 5 evidence, executed** against the real Qt 5.15.19 headers (`pkg-config --cflags Qt5Core`
gives `-I/usr/include/qt/QtCore -I/usr/include/qt`). `qt5-probe-old.cpp` carries the pre-fix
expression, `qt5-probe-new.cpp` the fixed helper verbatim, `qt5-probe-qa.cpp` the QA cast:

| command (run in the r2 log folder) | exit | what it shows |
|---|---|---|
| `g++ -std=c++20 -DQT_CORE_LIB -I/usr/include/qt/QtCore -I/usr/include/qt -fPIC -Wall -Wextra -c qt5-probe-old.cpp` | **1** | `no matching function for call to 'min(long int&, int)'` — the reviewer's blocker (`qt5-compile-old.log`) |
| same flags, `qt5-probe-new.cpp` | **0** | the fixed helper compiles (`qt5-compile-new.log`) |
| same flags + `-Wconversion`, `qt5-probe-new.cpp` | **0** | no warning from the helper (`qt5-compile-new-conv.log`) |
| same flags + `-Wconversion`, `qt5-probe-qa.cpp` | **0** | `warning: conversion from 'long long int' to 'int' may change value` at the probe's `mid()` line (`qt5-compile-qa.log`) |

No whole LMMS Qt 5 build was run here (this host has the Qt 5.15.19 headers; the configured build
tree is Qt 6), so the header-level compile above is the executed check — and it compiles the
helper's exact text.

**Rebuild, focused regression and the silent-renderer negative control (Qt 6 tree, r2 logs):**

| command | exit |
|---|---|
| `cmake --build build --target SessionSchedulerRenderTest -j4` | **0** (`build-1.log`) |
| `cd build/tests && ctest -R SessionSchedulerRenderTest --output-on-failure` | **0**, `100% tests passed out of 1` (`test-1.log`) |
| probe installed, `git diff -- src/core/SessionAudioCells.cpp > fix.patch`, `git apply -R`, `git apply` | **0 / 0 / 0** (`probe-steps.log`) |
| `cmake --build build --target SessionSchedulerRenderTest -j4` | **0** (`build-red.log`) |
| `cd build/tests && ctest -R SessionSchedulerRenderTest --output-on-failure` | **8**, `Totals: 7 passed, 1 failed` (`test-red.log`) |
| `./SessionSchedulerRenderTest` | **1** (`test-red-direct.log`): `PASS launchedClipChangesTheRender()`, `FAIL! launchedCellAudioIsInTheRender() … first_frame=-1` |
| `git apply -R fix.patch`, rebuild | **0 / 0** (`probe-steps.log`, `build-green.log`) |
| `cd build/tests && ctest -R SessionSchedulerRenderTest --output-on-failure` | **0** (`test-green.log`) |
| `./SessionSchedulerRenderTest` | **0**, `Totals: 8 passed`, `first_frame=0` (`test-2-direct.log`) |
| `python3 …/feature_check.py <worktree>` | **0**, every row PASS (`gates-1.log`) |

The portability fix changes no behaviour: the same case fails under the silent-renderer probe and
passes without it, both runs logged above, and the working tree is clean of the probe
(`git diff -- src/` is empty, `git status --porcelain` shows only the test file).

## What changed (tests only — no product file touched)

Three files, no product code: the test, its registration reason, and this report.

- `tests/src/core/SessionSchedulerRenderTest.cpp:107` `cellAudio()` — the cell's clip:
  deterministic +-0.25 per frame from a fixed LCG, distinct from the arrangement clip's pattern.
- `:124` `signsOf()`, `:145` `pcmData()`, `:160` `leftSigns()`, `:177` `firstSignRun()` —
  the measurement: the render is searched for the clip's first `kMarkerFrames` (= 64, `:88`)
  LEFT-channel **signs, in order**. Signs are invariant under any positive gain (track volume,
  pan law, master fader), so the check cannot be satisfied by a level coincidentally matching,
  and 64 frames of the cell's own pseudo-random sequence cannot occur by accident (2^-64).
- `:343` `buildFixture( bool withSessionAudio = false )` — the three existing cases call it
  unchanged (default argument), so their fixtures and bytes are untouched
  (`no-launch-run1/2` and `gate-cancelled` still hash to `1bf81f9c…40a66e` before and after).
- `:375` `addSessionCellAudio()` — the same two steps `publishSessionCell()` takes: publish the
  cell's content (`publishSlotContent(0, 0, -1, 0, false, 0, clip)`, the AUDIO-cell shape:
  patternId -1 WITH its clip) and give the column its renderer (`SessionCellPlayHandle` on the
  sample track). No plugin, no file — the fixture stays plugin-free.
- `:280` `launchedCellAudioIsInTheRender()` — the regression test: render before, launch,
  render after; assert the launch reached the audio thread, the never-launched render does NOT
  carry the cell's audio, the launched render DOES (`:300`), and the bytes differ. It prints the
  match offset as evidence (`AB_EVIDENCE launched-cell-audio first_frame=0`).
- `tests/upstream-modifications.txt` (the entry for this inherited test file, line 2249) — the
  reason for the fork's divergence now also names this cluster, as the registration rule asks.

Nothing runs on the audio thread: the new code is test-side model-thread setup and file parsing.
No control command, no undo step, no limit, no saved format.

## Round 1 — commands and exit codes (logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-306.r1/logs`)

Baseline, before any edit:

- `cmake --build build --target SessionSchedulerRenderTest -j4` → **EXIT 0** (`build-1.log`)
- `cd build/tests && ctest -R SessionSchedulerRenderTest --output-on-failure` → **EXIT 0**,
  `1/1 … Passed 0.60 sec` (`test-1.log`)

New test built and run (product untouched — it PASSES, which is how I learned the product path
works; the first build failed to compile because of my own `std::min(int, qsizetype)`:
**EXIT 2** in `build-2.log`):

- `cmake --build build --target SessionSchedulerRenderTest -j4` → **EXIT 0** (`build-3.log`)
- `cd build/tests && ctest -R SessionSchedulerRenderTest --output-on-failure` → **EXIT 0**
  (`test-2.log`)
- `./SessionSchedulerRenderTest` → **EXIT 0**, `Totals: 8 passed, 0 failed, 0 skipped`
  (`test-3-direct.log`), then after adding the offset evidence: **EXIT 0**, 8 passed
  (`test-4-direct.log`, `AB_EVIDENCE launched-cell-audio first_frame=0`)

Step 4b — proof the test catches the bug. No product file is part of this fix, so the product
side was demonstrated the only honest way: by breaking the session cell's renderer and showing
the new assertion fails where the old one does not.

```
git diff -- src/core/SessionAudioCells.cpp > $LOG/fix.patch   # DIFF_EXIT=0, 12-line patch
git apply -R $LOG/fix.patch                                   # REVERSE_APPLY_EXIT=0
git apply $LOG/fix.patch                                      # APPLY_EXIT=0 (probe active)
```

- `cmake --build build --target SessionSchedulerRenderTest -j4` → **EXIT 0** (`build-red.log`)
- `cd build/tests && ctest -R SessionSchedulerRenderTest --output-on-failure` → **EXIT 8**
  (`test-red.log`): `Totals: 7 passed, 1 failed`
- `./SessionSchedulerRenderTest` → **EXIT 1** (`test-red-direct.log`):
  `PASS launchedClipChangesTheRender()` and
  `FAIL! launchedCellAudioIsInTheRender() 'at >= 0' returned FALSE … first_frame=-1`
- restore: `git apply -R $LOG/fix.patch` → **REVERSE_APPLY_EXIT=0** (`sensitivity-step2.log`);
  `git status --short` shows only the test file
- `cmake --build build --target SessionSchedulerRenderTest -j4` → **EXIT 0** (`build-green.log`)
- `cd build/tests && ctest -R SessionSchedulerRenderTest --output-on-failure` → **EXIT 0**
  (`test-green.log`); `./SessionSchedulerRenderTest` → **EXIT 0**, 8 passed
  (`test-green-direct.log`)

After the last comment/cast tidy-up, rebuilt and rerun:

- `cmake --build build --target SessionSchedulerRenderTest -j4` → **EXIT 0** (`build-5.log`)
- `cd build/tests && ctest -R SessionSchedulerRenderTest --output-on-failure` → **EXIT 0**
  (`test-5.log`)

Wider family (same command family, `ctest -R Session`, 39 entries) → **EXIT 8**
(`test-family.log`): `18% tests passed, 32 tests failed out of 39` — 7 passed, including
`SessionSchedulerRenderTest`. The failures are environmental, not this change: 31 are
`Not Run` because this build tree has only `SessionSchedulerRenderTest` built
(`Unable to find executable: …/build/tests/SessionPlaybackTest` and so on), and
`ControlSessionTransitions` (the 32nd) fails its
"launched MIDI cell sounds" / "landed clip sounds in the arrangement" checks with `None LUFS`
— it needs the tripleoscillator plugin, which this build does not provide. Neither touches the
file I changed.

Gates (`feature_check.py`, saved table and unpiped exit code in `gates-1.log`):

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` →
  **EXIT 0** (1 changed file, `gates-1.log`; and again for the final 3 changed files,
  `gates-2.log`): fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression PASS,
  check-namespace PASS, no-tautology PASS, doc-figures PASS, complexity PASS
  (`no new item in your files`), file-length PASS (`no new item in your files`).
  `bash tests/fork-sources-gate.sh` after the manifest edit → **EXIT 0**
  (`gate-fork-sources-2.log`).

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  This fix has no product hunk: the render path is correct (`src/core/SessionAudioCells.cpp:109`,
  `:241`; `src/core/SessionPlayback.cpp:149`, `:225`; `src/core/Song.cpp:678-683`) and the
  defect was the test's weak assertion. So the revert was done the other way round, against a
  deliberately broken renderer, which is the state the finding says the old test cannot see:
  probe applied → `ctest` **EXIT 8**, binary **EXIT 1**, new case FAILED with
  `first_frame=-1` while `launchedClipChangesTheRender` PASSED (`test-red.log`,
  `test-red-direct.log`); probe reversed → `ctest` **EXIT 0**, binary **EXIT 0**, 8 passed
  (`test-green.log`, `test-green-direct.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
  values it uses).** The cell's clip is a fixed LCG (`:107`), the arrangement clip an integer
  formula, and the launch is driven by the render's own transport clock: `ProjectRenderer` is
  driven synchronously (`renderer.startProcessing(); renderer.wait();`, unchanged from the
  existing cases), so there is no sleep, no timer and no polling. The measurement compares the
  first 64 frames' signs, not a timestamp or a level. Both runs in this session gave the same
  hashes and the same `first_frame=0`.
- **The fix is at the cause and complete: every caller and sibling of what you changed was
  checked and stays consistent.** The only callers of the changed helper are the four cases in
  this file; the three that predate the fix keep the default fixture and still hash exactly as
  before (`1bf81f9c…40a66e` for `no-launch-run1/2` and `gate-cancelled`, `6b07c1…b328` for
  `launched-trigger`). Siblings: `SessionPlaybackRenderTest` already proves a MIDI cell's audio
  through a real instrument and owns the empty-cell silence control
  (`tests/src/core/SessionPlaybackRenderTest.cpp:243`); `SessionAudioCellPlaybackTest` proves the
  audio-cell renderer per period. The new case covers the gap they left — an audio cell's clip in
  the real export path — and duplicates no assertion. No product file, header, command or
  registration list needed a change: the test file is already registered
  (`tests/upstream-modifications.txt`, cluster 37881021912).
- **No collateral damage: old projects and saved data still load as before, and any limit or
  check you added does not hit other callers that legitimately exceed it.** No product code,
  no saved-format field and no limit changed. Inside the binary, the case that runs after the new
  one (`gateReleasedBeforeTheBoundaryLeavesTheRenderUnchanged`) is byte-identical to the
  never-launched render, which also proves the added play handle and published content do not
  leak past `clearProject()`.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
  contract that shows it.** Not applicable — the verdict is FIXED and the evidence is above.
- **Qt 5.15 / MSVC / macOS portability (the ci-compile send-back).** `pcmData()` takes its size
  type from `QByteArray::size()` (`:153-155`), so `std::min` and `mid()` receive matching types on
  Qt 5 (`int`) and Qt 6 (`qsizetype`), with no `qsizetype` spelling left in the helper and nothing
  Qt-6-only. Compiled against the real Qt 5.15.19 headers: pre-fix **EXIT 1**, fixed **EXIT 0**
  (and **EXIT 0** under `-Wconversion` with no warning from the helper). MSVC and macOS were not
  built here; the code uses no compiler- or platform-specific construct beyond `decltype` on a
  member function, which both support.
- **Completeness along the real path.** The fixture publishes the cell exactly as
  `publishSessionCell()` does (AUDIO shape: patternId -1 with the clip) and installs the renderer
  the way `sessionaudio::prepare()` does on a sample track, then goes through the product's real
  export path (`ProjectRenderer`), the same one `lmms render` uses. Edge cases tried: no launch
  (cell audio absent), launch (cell audio present, at frame 0), and a following case with a
  fixture that has no cell audio (silent take-over, unchanged bytes).

## Other findings

- `ctest -R Session` in this build tree: 31 `Session*`/`ControlSession*` entries are `Not Run`
  (binaries not built here) and `ControlSessionTransitions` fails twice for want of the
  tripleoscillator plugin (`None LUFS`). Pre-existing environment gaps; my change cannot reach
  them (different targets, test-only edit).
- This host has the Qt 5.15.19 headers and pkg-config metadata but no LMMS Qt 5 build tree, so
  Qt 5 was exercised through a header-level compile of the helper (round 2), not a full build.
- The old `launchedClipChangesTheRender()` case is kept as the "the launch fires at all" control
  next to the new one, rather than rewritten: together they separate "the launch fired" from
  "the session clip sounded". The wider `ctest -R Session` family still reports the environment
  gaps above; nothing else was touched.
