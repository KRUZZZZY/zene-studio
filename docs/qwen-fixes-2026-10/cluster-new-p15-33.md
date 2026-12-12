FIXED

new-p15-33: clip-to-tempo mapping can overflow signed tick arithmetic (round 2: the first hit's own tick)

Decision: REAL. A clip's timeline position is a tick a project file chooses, and the beat map derived
its first tick and each later beat tick from it in 32-bit arithmetic. Round 1 checked the later beat
offsets but still read the first hit through `SampleClip::timelinePosAt`, whose own sum overflowed
before the check: the reviewer was right, that half was not fixed. It is now.

## Evidence (file:line, this tree)

- `tick_t` is `std::int32_t` (`include/LmmsTypes.h:35`).
- A clip's timeline position is not bounded on the load path: `SampleClip::loadSettings` reads the
  file's `pos` and calls `movePosition` (`src/core/SampleClip.cpp:1089-1092`), and
  `Clip::movePosition` clamps at zero only (`src/core/Clip.cpp:284-291`). The control API's own
  `clip.move`/`clip.create` bound `position` to `MaxSongLength` (`include/Song.h:81` = 9,999 bars =
  1,919,808 ticks), but a loaded project does not go through a schema: `pos="2147483642"` loads a clip
  at that tick.
- **Round 1 (still not enough):** `event.tick = first + i * beats * beatTicks` in `tick_t`, with
  `first = clip.timelinePosAt(hits.front()).getTicks()`. The later offsets were checked, but
  `timelinePosAt` computed `originTicks + offset` in `int` (`src/core/SampleClip.cpp:1012` before this
  round), so a clip whose own first hit is past `INT32_MAX` overflowed there - undefined behaviour -
  before the beat-map check ran. Measured in round 2 with the product change reversed (test-10.log):
  both refusal slots fail because nothing refuses by name.
- **Round 2 fix, at the cause:**
  - `SampleClip::timelineTickAt()` (`src/core/SampleClip.cpp:993-1024`, declared `include/SampleClip.h:155-164`)
    is the mapping in `qint64`: `originTicks` is `startPosition + startTimeOffset` widened before the
    sum, and the source-frame offset is added in 64-bit. No narrowing happens inside it.
  - `SampleClip::timelinePosAt()` (`src/core/SampleClip.cpp:1026-1034`) is now that value clamped into
    `tick_t` (bit for bit the old sum inside the type; the nearest tick outside it, where the old
    expression overflowed).
  - `beatMapTick`/`beatMapEvents` (`src/core/ControlCommandsTransportMap.cpp:532` `beatMapWideTick`,
    `:538` `beatMapTickInRange`, `:547-575` `beatMapEvents`) read the first hit WIDE
    (`clip.timelineTickAt(hits.front())`, `:559`), add every beat offset in 64-bit (`:562`), and refuse
    the whole mapping if any tick leaves `[0, INT32_MAX]` (`:563-568`), clearing the events so nothing
    is written.
  - The handler (`:597-605`) answers `ControlErrorKind::Refused` with the tick it could not place:
    "the beat map would run past the last tick the tempo map can carry (2147483647): an event would
    sit at tick &lt;wide&gt;". The refusal returns before `editMapWithUndo`, so no map write, no undo step
    and no control command was added (the `ControlCommandsSnapshot` canary is untouched).

## Callers and siblings

- `beatMapEvents()` has exactly one caller (the `tempo_map_from_clip` handler, `:600`); it is not
  declared in any header. `beatMapWideTick`/`beatMapTickInRange` are file-local in the same anonymous
  namespace.
- `timelineTickAt()` is new and public; `timelinePosAt()` keeps its signature and its exact in-range
  answers, so every existing caller (`ClipTransients`, slicing, warp quantise, the GUI overlays)
  behaves as before inside the type and gets a defined clamp outside it instead of undefined
  behaviour.
- The other writers of the tempo-map family never derive a tick: `transport.tempo_map_add`/
  `tempo_map_remove` take theirs from the schema, and `tickProperty()` is `integerProperty(0,
  0x7fffffff)` (`src/core/ControlVocabulary.cpp:117-120`). That is why the derived path needed its own
  check, and why the check cannot reject a legal call.

## Regression tests

The slots are declared in `tests/src/core/AudioEditingTest.cpp:552-557` and defined in
`tests/src/core/AudioEditingTestParts1.h` (included at `:561`), the parts-header pattern this repo
already uses (`tests/src/core/ArrangeToolsTestParts1.h`). They were split out because the file-length
gate counts code lines and beat mapping pushed `AudioEditingTest.cpp` over 500 (gate-1.log, `NEW: new
file over 500 lines: tests/src/core/AudioEditingTest.cpp (514)`); the split restores it and gate-2.log
passes.

- `aFirstHitPastTheLastTickIsRefused` (`AudioEditingTestParts1.h:48`) - a project-positioned clip at
  `INT32_MAX - 5`, whose first hit is therefore past the last tick: the mapping must fail as `Refused`,
  name a tick **beyond** `INT32_MAX` but **within one beat** of it (so it is the first hit itself, not a
  later offset), leave the map empty and inactive, and leave the undo depth unchanged.
- `aBeatMapPastTheLastTickIsRefused` (`:70`) - the retained later-offset case: a clip at
  `INT32_MAX - 50` whose first hit fits and whose third event does not; same assertions, and the named
  tick must be past `INT32_MAX`.
- `aBeatMapThatFitsTheTickRangeIsWritten` (`:90`) - the no-collateral case: a clip far enough back
  is written, one beat per hit, the map is **active**, and one `control.undo` empties it again.
- Helpers: `undoDepth()` (`:29`, `control.undo_depth`'s `depth`) and `refusedTick()` (`:36`, the first
  `tick <n>` in a refusal message).

## Test matrix

| Path | Test | Before this round's fix | After it |
| --- | --- | --- | --- |
| Normal mapping | `AudioEditingTest::aTempoMapFromAFreePerformance` (existing) | PASS | PASS (test-9, test-12) |
| Failure: first hit past the last tick | `aFirstHitPastTheLastTickIsRefused` | FAIL (test-1, test-5, test-10) | PASS (test-2, test-6, test-8, test-11) |
| Failure: later beat offset past it | `aBeatMapPastTheLastTickIsRefused` | FAIL (test-1, test-5, test-10) | PASS (test-2, test-6, test-8, test-11) |
| Boundary that fits | `aBeatMapThatFitsTheTickRangeIsWritten` | PASS (guard only) | PASS (test-2, test-8, test-11) |
| Exhaustion | map capacity (128 events) is not on the changed path; the refusal returns before the map is touched | unchanged | unchanged |
| Undo | refusal asserts the undo depth is unchanged; the written case is one `control.undo`, and the map is inactive again after it | - | asserted |
| Audio thread | the handler is the control thread; the change adds a 64-bit add/compare, no allocation, lock, wait or log, and reuses the caller's `std::vector` | - | - |
| Platforms | no Qt-6-only API: `qint64`/`std::numeric_limits`/`std::clamp` are C++20, the tests use `QCOMPARE`/`QVERIFY`/`QRegularExpression` | - | - |

## Commands and results

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-33.r2/logs`. Builds are `-j4`; `ctest` runs
from `build/tests`; `<worktree>` is `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-33`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| RED build (three slots added, fix not yet) | `cmake --build build --target zene AudioEditingTest -j4` | 0 | build-1.log |
| RED run (must fail) | `./AudioEditingTest aFirstHitPastTheLastTickIsRefused aBeatMapPastTheLastTickIsRefused aBeatMapThatFitsTheTickRangeIsWritten` | 2 (2 failed: both refusals report no tick) | test-1.log |
| GREEN build (round-2 fix) | `cmake --build build --target zene AudioEditingTest -j4` | 0 | build-2.log |
| GREEN run | `./AudioEditingTest <the three slots>` | 0 (`Totals: 5 passed, 0 failed`) | test-2.log |
| Family run | `ctest -R AudioEditingTest --output-on-failure` | 0 | test-3.log |
| End-to-end control suite for this area | `ctest -R ControlAudioEditing --output-on-failure` | 0 | test-4.log |
| 4b: save the product diff | `git diff -- include/SampleClip.h src/core/SampleClip.cpp src/core/ControlCommandsTransportMap.cpp > <logs>/fix.patch` | 0 | apply-1.log (`DIFF_EXIT=0`) |
| 4b: revert the fix | `git apply -R <logs>/fix.patch` | 0 | apply-1.log (`REVERSE_APPLY_EXIT=0`) |
| 4b: rebuild reverted | `cmake --build build --target zene AudioEditingTest -j4` | 0 | build-3.log |
| 4b: run reverted (must FAIL) | `./AudioEditingTest <the three slots>` | 2 | test-5.log |
| 4b: reapply the fix | `git apply <logs>/fix.patch` | 0 | apply-1.log (`APPLY_EXIT=0`) |
| 4b: rebuild reapplied | `cmake --build build --target zene AudioEditingTest -j4` | 0 | build-4.log |
| 4b: run reapplied (must PASS) | `./AudioEditingTest <the three slots>` | 0 | test-6.log |
| Family run after the 4b cycle | `ctest -R AudioEditingTest --output-on-failure` | 0 | test-7.log |
| Gates (before the split) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 1 (`FAIL file-length: NEW: new file over 500 lines: tests/src/core/AudioEditingTest.cpp (514)`) | gate-1.log |
| Split: build | `cmake --build build --target zene AudioEditingTest -j4` | 0 | build-5.log |
| Split: focused run | `./AudioEditingTest <the three slots>` | 0 (`Totals: 5 passed, 0 failed`) | test-8.log |
| Split: family run | `ctest -R AudioEditingTest --output-on-failure` | 0 | test-9.log |
| 4b (final test file): save the product diff | `git diff -- include/SampleClip.h src/core/SampleClip.cpp src/core/ControlCommandsTransportMap.cpp > <logs>/fix.patch` | 0 | apply-2.log (`DIFF_EXIT=0`) |
| 4b: revert | `git apply -R <logs>/fix.patch` | 0 | apply-2.log (`REVERSE_APPLY_EXIT=0`) |
| 4b: rebuild reverted | `cmake --build build --target zene AudioEditingTest -j4` | 0 | build-6.log |
| 4b: run reverted (must FAIL) | `./AudioEditingTest <the three slots>` | 2 (both refusals FAIL, the fitting slot PASSES) | test-10.log |
| 4b: reapply | `git apply <logs>/fix.patch` | 0 | apply-2.log (`APPLY_EXIT=0`) |
| 4b: rebuild reapplied | `cmake --build build --target zene AudioEditingTest -j4` | 0 | build-7.log |
| 4b: run reapplied (must PASS) | `./AudioEditingTest <the three slots>` | 0 (`Totals: 5 passed, 0 failed`) | test-11.log |
| Family run, final tree | `ctest -R AudioEditingTest --output-on-failure` | 0 | test-12.log |
| Gates, final tree | `python3 .../feature_check.py <worktree>` | 0 (`RESULT: PASS`, 8/8) | gate-2.log |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** With
  the final test file: `git diff -- include/SampleClip.h src/core/SampleClip.cpp
  src/core/ControlCommandsTransportMap.cpp > fix.patch` (DIFF_EXIT 0), `git apply -R fix.patch`
  (REVERSE_APPLY_EXIT 0), rebuild (build-6.log, EXIT 0), run -> EXIT 2, `Totals: 3 passed, 2 failed`
  (test-10.log); `git apply fix.patch` (APPLY_EXIT 0), rebuild (build-7.log, EXIT 0), run -> EXIT 0,
  `Totals: 5 passed, 0 failed` (test-11.log). The same cycle was run earlier on the pre-split test file:
  test-5.log EXIT 2 and test-6.log EXIT 0. Both refusal slots are the ones that fail; the fitting slot
  passes either way, which is the point of keeping it.
- **The test is deterministic: no wall-clock timing, sleeps or races.** Positions are injected literally
  (`TimePos(std::numeric_limits<tick_t>::max() - 5)`, `- 50`, `- 4 * beatTicks - 1000`), the audio is
  `test::burstAudio()`, a fixed LCG (`tests/src/core/AudioBurstSupport.h:47-64`), the beat length comes
  from the song's own time-signature model, and the assertion on the refused tick is a range
  (`> INT32_MAX` and within one beat), not an exact onset frame. No clock, sleep, thread or realtime
  work in any slot.
- **The fix is at the cause and complete: every caller and sibling checked.** The first hit is now read
  wide (`SampleClip::timelineTickAt`, `src/core/SampleClip.cpp:993`), the same mapping narrowed for
  `timelinePosAt` (`:1026`) so no caller overflows either; the beat-map sum is 64-bit and refused with
  the offending tick (`src/core/ControlCommandsTransportMap.cpp:532-575`, `:597-605`); `beatMapEvents`
  has one caller; the sibling tempo-map verbs take schema-bounded ticks. See "Callers and siblings".
- **No collateral damage.** Old projects load exactly as before: nothing on the load path changed, and
  `timelinePosAt()` answers bit-for-bit the same inside `tick_t`. The new check only fires when a
  generated tick is outside `[0, INT32_MAX]`, which the map could never hold. A mapping that fits,
  including one ending near `INT32_MAX`, still writes and is active (test-8/test-11), the existing
  `aTempoMapFromAFreePerformance` still passes, and the `ControlAudioEditing` end-to-end suite passes
  (test-4.log, EXIT 0).
- **Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE**, so this item does not apply; the defect is
  shown at the pre-round-2 `src/core/SampleClip.cpp:1012` and `src/core/ControlCommandsTransportMap.cpp`
  (round-1 tree) and by test-1.log/test-5.log/test-10.log.
- **Sibling commands in the command file I changed.** `src/core/ControlCommandsTransportMap.cpp`
  registers the six tempo-map verbs only: `transport.tempo_map_get` (`:244`), `transport.tempo_map_add`
  (`:308`), `transport.tempo_map_remove` (`:371`), `transport.tempo_map_clear` (`:438`),
  `transport.tempo_map_set_active` (`:479`) and `transport.tempo_map_from_clip` (`:573`). The rest of
  the `transport.*` group the check lists lives in files this commit does not touch:
  `transport.audition_start`/`transport.audition_stop` (`src/core/ControlCommandsRange.cpp:519`, `:532`),
  `transport.groove` and `transport.midi_options` (`src/core/ControlCommandsNotePlayback.cpp:335`,
  `:340`), `transport.panic` (`src/core/ControlCommandsNoteMoves.cpp:231`), `transport.low_latency`
  (`src/core/ControlCommandsLowLatency.cpp:206`), `transport.metronome_options` and
  `transport.punch_here` (`src/core/ControlCommandsRecordTools.cpp:269`, `:276`), `transport.punch_set`,
  `transport.punch_clear` and `transport.punch_get_state` (`src/core/ControlCommandsPunch.cpp:236`,
  `:270`, `:296`), `transport.record_options` (`src/core/ControlCommandsRecordingPass.cpp:147`), and
  `transport.play`, `transport.record`, `transport.get_state` (`src/core/ControlCommandsTransport.cpp:130`,
  `:156`, `:306`). Inside the changed file the five sibling tempo-map verbs take their tick from the
  schema (`tickProperty()` = `[0, INT32_MAX]`), so they neither derive a tick nor reach the new check,
  and the changed verb's result shape (`events`, `first_tick`, the map summary) is unchanged.

## Reviewer points, round 1

- **"A first hit beyond tick_t's maximum invokes signed overflow before the beat-map range check."**
  Fixed as described: `timelineTickAt()` computes origin and offset in `qint64`, the beat map refuses
  on it, and `aFirstHitPastTheLastTickIsRefused` drives a clip whose first hit is past the last tick
  (`INT32_MAX - 5` plus a source offset of about ten ticks) and fails without the fix (test-10.log).
- **"The successful map's active state and the refusal's absence of an undo step are not asserted."**
  Now asserted: `QVERIFY(map.active())` in the fitting slot, `QCOMPARE(undoDepth(), depthBefore)` in
  both refusal slots (`tests/src/core/AudioEditingTestParts1.h:64`, `:85`, `:101`).
- **"Untracked Testing/Temporary files were left untouched."** `git status --short --untracked-files=all`
  is empty in this tree; the only `Testing/` directory is `build/tests/Testing`, inside the ignored
  build tree (status-2.log).
- **"Five SlicerT slots skipped because the plugin was unavailable."** Pre-existing and not mine: they
  are the four `slicing*` slots and `slicerWaveformEditsPublishChanges`, which `QSKIP` when
  `clip.slice_to_instrument` answers `Requires` (no SlicerT in this build). The three beat-map slots
  have no skip and none was added anywhere (`git diff` adds no `QSKIP`/`QEXPECT_FAIL`).

## Other findings

- `TimePos::endPosition()` sums `m_startPosition + m_length` in `int` (`include/Clip.h:131-135`), so the
  same loaded-clip position can overflow there. Not fixed here: a different call site with its own
  callers, outside this finding.
- Every other tempo-map tick is schema-bounded to `[0, 0x7fffffff]` (`tickProperty()`), so the map's own
  `tick_t` domain is reachable only through a loaded project; a load-time clip-position ceiling (as
  `DawProjectReadTracks.cpp:95-104` has for `.dawproject`) would close the whole family at the source.
