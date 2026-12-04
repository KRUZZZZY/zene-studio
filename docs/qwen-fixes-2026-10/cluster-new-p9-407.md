FALSE-POSITIVE

# cluster new-p9-407 - "A clip with only pre-fades can skip its pre-fade render path"

The finding says `needsClipEdits()` ignores `m_preFaded`, so a clip with pre-fades, neutral gain and no
automatic fade never reaches `applyPreFaded()`. That cannot happen: `needsClipEdits()` already reads the
pre-fades, through `ClipEdits::isNeutral()`.

## Evidence (file:line)

- `src/core/SamplePlayHandle.cpp:688` - `needsClipEdits() const { return !m_edits.isNeutral() || m_autoFaded; }`.
- `include/ClipEdits.h:164` - `isNeutral()` is `gain == 1.0f && !polarityInverted && !hasFade() && !hasEnvelope() && !hasPreFade()`.
  A clip with pre-fades is therefore never neutral, so `needsClipEdits()` is true for it with unity gain and no
  automatic fade.
- `include/ClipEdits.h:171` - `hasPreFade()` is `preFadeInTicks > 0 || preFadeOutTicks > 0`.
- `src/core/SamplePlayHandle.cpp:516` - `m_edits = withValidOffsetFades(clip->clipEdits(), ...)` copies the clip's edits. That
  function (`src/core/ClipEdits.cpp:203-213`) only touches the offset-fade fields and the gap marker; it never clears
  `preFadeInTicks` / `preFadeOutTicks`. So `m_edits.hasPreFade()` holds whenever `m_preFaded` can be set.
- `src/core/ClipPreFades.cpp:125` + `:80-85` - `snapshotPreFades()` sets `m_preFaded = true` (`:139`) only when
  `prefades::engaged(clip)`, which requires `edits.hasPreFade()`. So `m_preFaded` implies `!m_edits.isNeutral()`.
- `src/core/SamplePlayHandle.cpp:529` - `snapshotClipEdits()`'s own early return uses `editsOrAutoFade()` (`:681`), which
  also goes through `isNeutral()`, so the snapshot (`m_clipFrames`, fade frames, `m_envelopeStart`) is taken for a
  pre-fade-only clip. `snapshotPreFades()` runs after it (`:485`).
- `src/core/SamplePlayHandle.cpp:950-953` - `play()` calls `applyClipEdits()`, which starts with
  `if (m_preFaded) { applyPreFaded(buffer, frames); return; }` (`:692`). The specialised path runs, and it already
  applies gain, polarity and the automatic edge fade itself (`ClipPreFades.cpp:150-161`), so "ensure pre-fade processing also
  applies ordinary clip edits" is already true.
- Runtime: `tests/src/core/W3EngineTest.cpp:557-585` (`aTrimmedClipSoundsItsHiddenAudioBeforeItsStart`) is the reported
  scenario: a clip whose only edit is `clip.pre_fade` fade_in/fade_out 24 (gain 1, default auto-fade 0). It asserts the
  first rendered frame is exactly 0 (the pre-fade ramp's start) and that the hidden audio sounds in later periods.
  It passes on this branch unchanged (below).
  Caveat: the tone's first sample may itself be near zero, so that assertion alone is weaker evidence than the code path
  above; I did not add a sharper discriminating test (see Self-check).

## Commands (logs in the log folder)

| # | Command | EXIT |
|---|---|---|
| 1 | `cmake --build build --target zene W3EngineTest -j4 > logs/build-1.log 2>&1` | 0 |
| 2 | `cd build/tests && ctest -R W3EngineTest --output-on-failure > logs/test-1.log 2>&1` | 0 (1/1 passed) |
| 3 | `cd build/tests && ./W3EngineTest aTrimmedClipSoundsItsHiddenAudioBeforeItsStart > logs/test-2.log 2>&1` | 0 (`PASS`, 3 passed 0 failed) |

These ran in a delegate session (the log folder was read-only for it); the logs were copied unchanged into the log folder.
No product code changed, so there is no RED/GREEN pair.

## Self-check

- **Regression test fails without / passes with the fix:** not applicable, there is no product change. The existing
  test above passes on the unchanged branch.
- **Deterministic:** nothing was added; the existing test uses one thread, a fixed 1 s tone and direct `play()` calls, no timing.
- **Fix at the cause and complete:** no fix; the claimed gap does not exist (see Evidence). Callers/siblings checked:
  `needsClipEdits` has one caller (`SamplePlayHandle.cpp:950`); `editsOrAutoFade` (`:681`) uses the same predicate.
- **No collateral damage:** no product, header, test, or saved-data change; only this report.
- **Realtime/undo/commands:** untouched; no control command added.
- **FALSE-POSITIVE code reference:** `src/core/SamplePlayHandle.cpp:688` with `include/ClipEdits.h:164`.
- **Unverified:** I did not run a probe that proves `applyPreFaded` (rather than the plain path) produced the output; that
  rests on the code reading above.

Delegation: Haiku unavailable (plan limit). DeepSeek ran the build, the ctest run and the single-test run (commands 1-3); I read the
exit codes and the test line in its report and copied the logs. All code reading and the verdict were mine.

## Other findings

None.
