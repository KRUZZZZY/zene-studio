FIXED

new-p15-33: clip-to-tempo mapping can overflow signed tick arithmetic

Decision: REAL. The beat map adds a per-hit beat offset to the clip's first tick in `tick_t`, and the first tick is a value a project file chooses.

- `tick_t` is `std::int32_t` (`include/LmmsTypes.h:35`).
- Before the fix the arithmetic was `event.tick = first + static_cast<tick_t>(i) * beats * beatTicks;` at `src/core/ControlCommandsTransportMap.cpp:539` on HEAD `3f0657056d` (the finding's `:538`; the line has not moved since the report).
- `first` is `clip.timelinePosAt(hits.front()).getTicks()` (`src/core/ControlCommandsTransportMap.cpp:532` at HEAD), and a clip's timeline position is not bounded on the load path: `SampleClip::loadSettings` reads the file's `pos` attribute and calls `movePosition` (`src/core/SampleClip.cpp:1089-1092`), and `Clip::movePosition` clamps at zero only (`src/core/Clip.cpp:284-291`). The control API's own `clip.move`/`clip.create` bound `position` to `MaxSongLength` (`include/Song.h:81` = 9,999 bars = 1,919,808 ticks), but a loaded project does not go through a schema; `pos="2147483000"` loads a clip at that tick.
- With the tail of the map near `INT32_MAX`, `first + i * beats * beatTicks` overflows: undefined behaviour in `tick_t`, and a wrapped negative tick. What actually stopped the write before the fix was `TempoMap::validEvent()`'s `event.tick < 0` rule (`src/core/TempoMap.cpp:97-101`) inside `TempoMap::set()` (`src/core/TempoMap.cpp:189-192`), so the command answered the generic `mapRefusal()` (`src/core/ControlCommandsTransportMap.cpp:234-238`: "the tempo map is full (128 events) or refused the event"). Measured pre-fix, test-1.log and test-4.log: `FAIL! : AudioEditingTest::aBeatMapPastTheLastTickIsRefused() ... (the tempo map is full (128 events) or refused the event)`. The refusal was incidental to the wrap, not a check on the arithmetic.

Fix at the cause

- `beatMapTick()` (`src/core/ControlCommandsTransportMap.cpp:531-537`) computes the tick in `qint64` - `first` widened, the `i * beats * beatTicks` product widened - and returns false when the result is outside `[0, INT32_MAX]`.
- `beatMapEvents()` (`:542-568`) now fills an out-parameter and returns false when any generated tick leaves that range, clearing the vector first, so a refusal writes nothing. Its empty-and-true case keeps its old meaning ("fewer than two hits"), which the handler still answers as `NotFound` (`:597`).
- The handler (`:591-596`) answers `ControlErrorKind::Refused` naming the limit ("the beat map would run past the last tick the tempo map can carry (2147483647)"). The refusal returns before `editMapWithUndo()`, so no tempo-map write, no undo step and no control command was added (the `ControlCommandsSnapshot` canary is untouched).

Callers and siblings

- `beatMapEvents()` had exactly one caller (the `registerFromClipCommand` handler, now updated) and is not declared in any header; `beatMapTick()` is new and file-local. No header changed, so no extra target needed rebuilding beyond `zene` and this test.
- The other writers of the same command family never derive a tick: `transport.tempo_map_add`/`tempo_map_remove` take theirs from the schema, and `tickProperty()` is `integerProperty(0, 0x7fffffff)` (`src/core/ControlVocabulary.cpp:117-120`). That is why the derived path needed its own check, and why the check cannot reject a legal call: every other tempo-map tick is already inside `[0, INT32_MAX]` by schema.
- The wider type the value flows into is the result's `first_tick`, already published as `qint64` (`:612`).

Regression test

`tests/src/core/AudioEditingTest.cpp` (the existing beat-mapping test file), two slots:

- `aBeatMapPastTheLastTickIsRefused()` - the same four-burst clip the existing test uses, moved to `INT32_MAX - 50`; the mapping must fail as `Refused` with the "past the last tick" message and leave the map empty and inactive.
- `aBeatMapThatFitsTheTickRangeIsWritten()` - the same clip far enough back that every tick fits: the mapping is written, each event exactly one beat after the one before, and one `control.undo` clears it. This is the no-collateral guard: the new check must not reach a mapping that lands inside the range.

Test matrix

| Path | Test | Before the fix | After the fix |
| --- | --- | --- | --- |
| Normal mapping | `AudioEditingTest::aTempoMapFromAFreePerformance` (existing) | PASS (test-1) | PASS (test-6) |
| Failure (out of range) | `aBeatMapPastTheLastTickIsRefused` | FAIL (test-1, test-4) | PASS (test-3, test-5, test-6) |
| Boundary that still fits | `aBeatMapThatFitsTheTickRangeIsWritten` | PASS (no-collateral guard, test-1) | PASS (test-3, test-5, test-6) |
| Exhaustion | map capacity (128 events) is not on the changed path; the refusal returns before the map is touched, so `set()` is never reached | unchanged | unchanged |
| Undo | the refusal returns before `editMapWithUndo`, so it records no step; the written case is one `control.undo` (asserted) | unchanged | unchanged |
| Audio thread | the handler is the control thread; the change adds one 64-bit compare, no allocation, lock, wait or log, and reuses the caller's `std::vector` | - | - |
| Platforms | no Qt-6-only API; `qint64`/`std::numeric_limits` are C++20 and the tests use `QCOMPARE`/`QVERIFY` only | - | - |

Commands and results

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-33.r1/logs`. Builds are `-j4`; `ctest` runs from `build/tests`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| RED build (test added, fix not yet) | `cmake --build <worktree>/build --target AudioEditingTest -j4` | 0 | build-1.log |
| RED run (must fail) | `ctest -R AudioEditingTest --output-on-failure` | 8 (`FAIL! : AudioEditingTest::aBeatMapPastTheLastTickIsRefused() 'mapped.errorMessage.contains(QStringLiteral("past the last tick"))' returned FALSE. (the tempo map is full (128 events) or refused the event)`) | test-1.log |
| GREEN build | `cmake --build <worktree>/build --target zene AudioEditingTest -j4` | 0 | build-2.log |
| GREEN run | `ctest -R AudioEditingTest --output-on-failure` | 0 (100% passed) | test-2.log |
| GREEN focused run | `./AudioEditingTest aBeatMapPastTheLastTickIsRefused aBeatMapThatFitsTheTickRangeIsWritten` | 0 (4 passed, 0 failed) | test-3.log |
| 4b: save the product diff | `git diff -- src/core/ControlCommandsTransportMap.cpp > <logs>/fix.patch` | 0 | apply-1.log (`DIFF_EXIT=0`) |
| 4b: revert the fix | `git apply -R <logs>/fix.patch` | 0 | apply-1.log (`REVERSE_APPLY_EXIT=0`) |
| 4b: rebuild reverted | `cmake --build <worktree>/build --target zene AudioEditingTest -j4` | 0 | build-3.log |
| 4b: run reverted (must FAIL) | `./AudioEditingTest aBeatMapPastTheLastTickIsRefused aBeatMapThatFitsTheTickRangeIsWritten` | 1 (same assertion; 3 passed, 1 failed) | test-4.log |
| 4b: reapply the fix | `git apply <logs>/fix.patch` | 0 | apply-1.log (`APPLY_EXIT=0`) |
| 4b: rebuild reapplied | `cmake --build <worktree>/build --target zene AudioEditingTest -j4` | 0 | build-4.log |
| 4b: run reapplied (must PASS) | `./AudioEditingTest aBeatMapPastTheLastTickIsRefused aBeatMapThatFitsTheTickRangeIsWritten` | 0 (4 passed, 0 failed) | test-5.log |
| Family run after the 4b cycle | `ctest -R AudioEditingTest --output-on-failure` | 0 (100% passed) | test-6.log |
| End-to-end control suite for this area | `ctest -R ControlAudioEditing --output-on-failure` | 0 (100% passed) | test-7.log |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (`RESULT: PASS`, 8/8 PASS) | gate-1.log |
| Pre-submit check (before the commit) | `python3 .../submit_check.py <worktree> new-p15-33` | 1 (expected: no commit, report missing) | submit-1.log |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** `git diff -- src/core/ControlCommandsTransportMap.cpp > fix.patch` (EXIT 0), `git apply -R fix.patch` (EXIT 0), rebuild (build-3.log, EXIT 0), run `./AudioEditingTest aBeatMapPastTheLastTickIsRefused aBeatMapThatFitsTheTickRangeIsWritten` -> EXIT 1, `Totals: 3 passed, 1 failed` (test-4.log); `git apply fix.patch` (EXIT 0), rebuild (build-4.log, EXIT 0), same run -> EXIT 0, `Totals: 4 passed, 0 failed` (test-5.log). The full binary also failed pre-fix (test-1.log, ctest EXIT 8) and passes post-fix (test-2.log and test-6.log, ctest EXIT 0).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It injects the clip position as a literal tick (`TimePos(std::numeric_limits<tick_t>::max() - 50)` and `- 4 * beatTicks - 1000`, with `beatTicks` read from the song's own time-signature model). The audio is `test::burstAudio()`, a fixed LCG (`tests/src/core/AudioBurstSupport.h:47-64`), so the four onsets are the same every run; there is no clock, sleep, thread or realtime work in either slot.
- **The fix is at the cause and complete: every caller and sibling checked.** One caller (`src/core/ControlCommandsTransportMap.cpp:591`), no header declaration; the derived tick is now 64-bit and range-checked (`:531-537`), and the sibling writers of the family take their tick from `tickProperty()` = `[0, INT32_MAX]` (`src/core/ControlVocabulary.cpp:117-120`), so no other path derives one. See "Callers and siblings" above.
- **No collateral damage.** Old projects load exactly as before: nothing on the load path changed, and the new check only fires when a generated tick would leave `[0, INT32_MAX]` - a tick the map could never hold (the pre-fix code wrapped to a negative tick that `TempoMap::validEvent()` rejected, test-1.log). A mapping that fits, including one ending near `INT32_MAX`, still writes (`aBeatMapThatFitsTheTickRangeIsWritten`, and the existing `aTempoMapFromAFreePerformance`), and the end-to-end control suite for this area passes (test-7.log, EXIT 0).
- **Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE**, so this item does not apply; the defect is shown at `src/core/ControlCommandsTransportMap.cpp:539` (HEAD `3f0657056d`) and the pre-fix failure in test-1.log/test-4.log.
- **Sibling commands in the command file I changed.** `src/core/ControlCommandsTransportMap.cpp` registers the six tempo-map verbs only: `transport.tempo_map_get` (`:244`), `tempo_map_add` (`:308`), `tempo_map_remove` (`:371`), `tempo_map_clear` (`:438`), `tempo_map_set_active` (`:479`) and `tempo_map_from_clip` (`:573`). Every command the check lists lives outside this file, in files this commit does not touch: `transport.audition_start`/`transport.audition_stop` (`src/core/ControlCommandsRange.cpp:519`, `:532`), `transport.groove` and `transport.midi_options` (`src/core/ControlCommandsNotePlayback.cpp:335`, `:340`), `transport.panic` (`src/core/ControlCommandsNoteMoves.cpp:231`), `transport.low_latency` (`src/core/ControlCommandsLowLatency.cpp:206`), `transport.metronome_options` and `transport.punch_here` (`src/core/ControlCommandsRecordTools.cpp:269`, `:276`), `transport.punch_set`, `transport.punch_clear` and `transport.punch_get_state` (`src/core/ControlCommandsPunch.cpp:236`, `:270`, `:296`), `transport.record_options` (`src/core/ControlCommandsRecordingPass.cpp:147`), and `transport.play`, `transport.record`, `transport.get_state` (`src/core/ControlCommandsTransport.cpp:130`, `:156`, `:306`). None of them is affected: their code and schemas are unchanged, and inside the changed file the five sibling tempo-map verbs take their tick from the schema (`tickProperty()` = `[0, INT32_MAX]`, `src/core/ControlVocabulary.cpp:117-120`), so they neither derive a tick nor reach the new check, and the changed verb's result shape (`events`, `first_tick`, the map summary) is unchanged. Evidence: the whole `AudioEditingTest` binary (test-6.log, EXIT 0) and the `ControlAudioEditing` end-to-end suite (test-7.log, EXIT 0) both pass.

## Other findings

- `SampleClip::timelinePosAt()` has the same unchecked 32-bit addition one level up: `originTicks + static_cast<int>(TimePos::fromFrames(...))` (`src/core/SampleClip.cpp:1012-1013`), and `TimePos::endPosition()` sums `m_startPosition + m_length` in `int` (`include/Clip.h:131-135`). A clip loaded at tick `INT32_MAX` with any positive source offset overflows there before the beat map sees it. Not fixed here: a different path with its own callers, outside this finding.
- Every other tempo-map tick is schema-bounded to `[0, 0x7fffffff]` (`tickProperty()`), so the map's own `tick_t` domain is reachable only through a loaded project; a load-time clip-position ceiling (as `DawProjectReadTracks.cpp:95-104` has for `.dawproject`) would close the whole family at the source.
