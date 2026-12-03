FALSE-POSITIVE

# gui-1203: "Adding a warp marker leaves the sample clip's cached image stale"

## Verdict and evidence

Luna's root cause is that `SampleClipView::updateSample` "schedules update() but does not set needsUpdate", so
`paintEvent` reuses its cached pixmap. That does not hold on this branch:

- `src/gui/clips/SampleClipView.cpp:96-98`: `updateSample()` calls `update()` first. `SampleClipView` does not
  declare its own `update` (`include/SampleClipView.h` only has `updateSample` at line 69), so the call resolves
  to `ClipView::update`.
- `include/ClipView.h:137`: `void update() override;` (virtual, overrides the QWidget one).
- `src/gui/clips/ClipView.cpp:233-242`: `ClipView::update()` sets `m_needsUpdate = true;` (line 239) and then calls
  `selectableObject::update()`. So `updateSample` does set the flag.
- `src/gui/clips/SampleClipView.cpp:578-584`: `paintEvent` takes the cached-pixmap early return only when
  `!needsUpdate()`. Nothing paints between `update()` and the thumbnail rebuild in `updateSample`, so the
  next paint redraws, including `paintWarpGuides` (line 679).
- The add path does emit `sampleChanged`: `src/core/SampleClip.cpp:705-718` (`setWarpMarkers`, called from
  `src/core/ControlCommandsWarp.cpp:253`) publishes the map and then `emit sampleChanged()`;
  `SampleClipView.cpp:87` connects it to `updateSample`.

### Behavioural proof (the finding's workflow, run on the unmodified product code)

I added `aMarkerAddedAfterTheClipPaintedInEditModeShowsAsALine` to
`tests/src/gui/Warp/SampleClipWarpRefusalTest.cpp` (the other warp-gesture GUI test; `SampleClipWarpEditTest.cpp` is
already past the 500-line gate). It turns on Edit warp markers through the real context menu, grabs the clip once
(filling the cached pixmap), double-clicks the body with `QTest::mouseDClick`, grabs it again and asserts the amber
guide covers more than half the rows of the marker's pixel column. It PASSES with no product change: the amber line
is drawn right after the double-click. No product file changed, so there is no red/green pair for a fix.

Sensitivity check (so the guard is not vacuous): with `src/gui/clips/ClipView.cpp:239` (`m_needsUpdate = true;`)
temporarily commented out, the same test FAILS with "the added marker is not drawn: the clip painted from a stale
cached image" (ctest EXIT=8, `test-mutant.log`), which is exactly the sweep's symptom. The line was restored
(`git checkout`, tree clean of src changes) and the test passes again. This shows the sweep's symptom would be
caught, and that the flag is set by the `update()` call in `updateSample`.

Limit of this evidence: the offscreen QPA platform and `QWidget::grab` stand in for the live window of the sweep.
The paint path is the same `paintEvent`, but I did not reproduce the sweep's own session and the evidence directory
named in the finding was not available to me. The sweep's observation may have another cause that I did not find
(for example a screenshot taken before the repaint ran, or a refused `warp.add`); that is unverified.

## Commands (logs in the run's logs folder)

- `cmake --build build --target SampleClipWarpRefusalTest -j4 > build-4.log 2>&1` EXIT=0
- `cd build/tests && ctest -R SampleClipWarpRefusalTest --output-on-failure > test-4.log 2>&1` EXIT=0
- `./SampleClipWarpRefusalTest -v1 > test-5-slots.log 2>&1` EXIT=0: 4 passed, 0 failed, 0 skipped, including the new slot
- Mutant: ClipView.cpp:239 commented out, `cmake --build ... > build-mutant.log` EXIT=0, ctest `> test-mutant.log` EXIT=8 (new slot FAILS); restored
- After restore: `cmake --build ... > build-6.log` EXIT=0, ctest `> test-6.log` EXIT=0
- `python3 .../feature_check.py <worktree>` EXIT=0, RESULT: PASS (re-run after the final commit, see gate-2.log)

## Self-check

- Regression test fails without the fix / passes with it: not applicable, there is no fix (FALSE-POSITIVE). The
  guard test passes on the unmodified code (EXIT=0) and fails (ctest EXIT=8) when the flag-setting line in
  `ClipView::update` is removed, see above.
- Deterministic: yes. Synthetic `QTest::mouseDClick` and `QWidget::grab` on the offscreen platform, a silent
  generated buffer, no sleeps, timers or wall-clock waits in the new slot (the shared menu helper's single-shot
  timers are the existing ones).
- Fix complete / siblings: no product code changed. `AutomationClipView`, `MidiClipView` and `PatternClipView` override
  `update()` too (include/*ClipView.h) and use the same `needsUpdate()` cache; I did not audit them.
- Collateral damage: none, no product code or saved data touched.
- FALSE-POSITIVE evidence: `ClipView.cpp:233-242` (sets `m_needsUpdate`), `ClipView.h:137`, `SampleClipView.cpp:96-98`,
  `SampleClipView.cpp:578-584`, `SampleClip.cpp:705-718`, plus the behavioural test above.

Delegation: none. Haiku was unavailable this session and the build/test runs were small, so I ran them myself;
DeepSeek was not used.
