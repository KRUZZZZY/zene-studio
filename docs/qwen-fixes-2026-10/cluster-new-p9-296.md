FIXED

Cluster new-p9-296: "Monstro reports release increments as milliseconds" (Luna patrol, BUG 4). The finding's line 1325 is line 1369 in this tree.

## Finding and evidence

REAL. `desiredReleaseTimeMs()` returned the envelope's per-sample increment as if it were a duration.

- Before the fix, [plugins/Monstro/Monstro.cpp:1369-1373](plugins/Monstro/Monstro.cpp:1369) returned `std::max(1.5f, std::max(m_env1_rel, m_env2_rel))`.
- `m_env1_rel` and `m_env2_rel` are increments, not durations: [plugins/Monstro/Monstro.cpp:1460-1461](plugins/Monstro/Monstro.cpp:1460) `m_env1_rel = 1.0f / ( m_env1Rel.value() / 1000.0f ) / m_samplerate;` and [plugins/Monstro/Monstro.cpp:1476-1477](plugins/Monstro/Monstro.cpp:1476) for envelope 2. The same expression is applied to the envelope in [plugins/Monstro/Monstro.cpp:852](plugins/Monstro/Monstro.cpp:852) (`m_env_phase[i] += m_env_rel[i]`), which is why it is per sample.
- At 4000 ms and 44.1 kHz the increment is 1 / 4 / 44100 = 5.67e-6, so the method returned the 1.5 ms floor.
- The contract it violates: [include/Instrument.h:168-175](include/Instrument.h:168) - "It returns the time in milliseconds that these instruments would like to have for their release stage" - and [include/Instrument.h:179-184](include/Instrument.h:179) converts it to frames.
- Impact on note cleanup: [src/core/NotePlayHandle.cpp:498](src/core/NotePlayHandle.cpp:498) sets `m_releaseFramesToDo` from `actualReleaseFramesToDo()` ([src/core/NotePlayHandle.cpp:534-537](src/core/NotePlayHandle.cpp:534)), which is `InstrumentSoundShaping::releaseFrames()` ([src/core/InstrumentSoundShaping.cpp:296](src/core/InstrumentSoundShaping.cpp:296)) -> `desiredReleaseFrames()`. With 1.5 ms the handle finishes 1.5 ms after note-off and the release tail is cut.
- The release knob's maximum is 4000 ms ([plugins/Monstro/Monstro.cpp:916](plugins/Monstro/Monstro.cpp:916), [:924](plugins/Monstro/Monstro.cpp:924)), and `MonstroInstrument::playNoteImpl` does not call `applyRelease` ([plugins/Monstro/Monstro.cpp:1119](plugins/Monstro/Monstro.cpp:1119), "we have our own release"), so the note-lifetime path above is the one that matters.

## Fix

[plugins/Monstro/Monstro.cpp:1374](plugins/Monstro/Monstro.cpp:1374): `const auto maxReleaseMs = std::max(m_env1Rel.value(), m_env2Rel.value());`, keeping the existing 1.5 ms floor at [:1375](plugins/Monstro/Monstro.cpp:1375). The configured model values are the durations the increments were derived from, so the reported time is exact at any sample rate.

- Callers and siblings: `desiredReleaseFrames()` is the only caller of the override ([include/Instrument.h:179-184](include/Instrument.h:179)); it is used by `Instrument::applyRelease` ([src/core/Instrument.cpp:250](src/core/Instrument.cpp:250)), `InstrumentSoundShaping::releaseFrames()` ([src/core/InstrumentSoundShaping.cpp:296](src/core/InstrumentSoundShaping.cpp:296)) and Kicker ([plugins/Kicker/Kicker.cpp:199](plugins/Kicker/Kicker.cpp:199)). Only Monstro's override changes; the others keep their own values.
- Both envelopes: the `std::max` over envelope 1 and 2 is kept, so the longer release is reported whichever envelope has it.
- Zero release: the envelope uses increment 1.0 for 0 ms ([plugins/Monstro/Monstro.cpp:1460](plugins/Monstro/Monstro.cpp:1460)); the model value is 0, so the 1.5 ms floor is reported exactly as before.
- Realtime: two model reads and a float max. No allocation, lock, wait or log, and the method is not called per sample (it is read when a note's release bookkeeping starts).
- Registration: `plugins/Monstro/Monstro.cpp` is inherited, so its entry in `tests/upstream-modifications.txt` was extended with this reason.

## Regression test

`NotePlaybackTest::monstroReportsConfiguredReleaseTime`, declared in [tests/src/core/NotePlaybackTest.cpp:468](tests/src/core/NotePlaybackTest.cpp:468) and defined in [tests/src/core/NotePlaybackTestParts1.h:290](tests/src/core/NotePlaybackTestParts1.h:290). No new file: the test lives in the existing Monstro test fixture, whose target already depends on the `monstro` module ([tests/CMakeLists.txt:3498-3500](tests/CMakeLists.txt:3498)).

The slot creates a track with the build's Monstro instrument, injects `e1rel`/`e2rel` through `restoreState`, and compares `desiredReleaseTimeMs()`. It is deterministic: no wall clock, sleeps, threads or rendering; the values are injected through the instrument's saved XML and the method is a pure read.

Test matrix:

| Path | Case | Covered by |
| --- | --- | --- |
| normal | e1rel = 4000, e2rel = 250 -> 4000 | the new slot |
| sibling envelope | e1rel = 250, e2rel = 4000 -> 4000 | the new slot |
| reconfiguration | after the first load, e1rel = 1234, e2rel = 0 -> 1234 | the new slot |
| zero/default | 0 / 0 -> the 1.5 ms floor | the new slot |
| exhaustion/max | 4000 ms is the knob maximum (Monstro.cpp:916, :924) | the new slot's first case |
| audio-thread constraints | the method is not on the render path and allocates nothing; the test renders nothing | reasoned above; existing `monstroNoteStartDoesNotAllocate` covers the note-start path |
| supported platforms | plain Qt model reads, no platform-specific code | builds here (Linux); same code path on Qt 5 and Qt 6 |

## Negative control

`LOGS` is `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-296.r1/logs`. Builds run from the worktree, tests from `build/tests`.

| Step | Command | EXIT | Result |
| --- | --- | --- | --- |
| Save only the product change | `git diff -- plugins/Monstro/Monstro.cpp > $LOGS/fix.patch` | 0 | — |
| Revert it | `git apply -R $LOGS/fix.patch` | 0 | `git status`: only the two test files remain modified |
| Rebuild the test target | `CCACHE_TEMPDIR=$TMPDIR cmake --build build --target NotePlaybackTest -j4 > $LOGS/build-negative-1.log 2>&1` | 0 | monstro rebuilt through the target dependency |
| Run the new test | `./NotePlaybackTest monstroReportsConfiguredReleaseTime > $LOGS/test-negative-1.log 2>&1` | 1 | `FAIL! ... Actual 1.5 ... Expected 4000`; Totals: 2 passed, 1 failed |
| Restore the fix | `git apply $LOGS/fix.patch` | 0 | — |
| Rebuild | `CCACHE_TEMPDIR=$TMPDIR cmake --build build --target NotePlaybackTest -j4 > $LOGS/build-restored-1.log 2>&1` | 0 | — |
| Run the new test | `./NotePlaybackTest monstroReportsConfiguredReleaseTime > $LOGS/test-restored-1.log 2>&1` | 0 | 3 passed, 0 failed |

## Commands and exit codes

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| Build the test target, RED | `CCACHE_TEMPDIR=$TMPDIR cmake --build build --target NotePlaybackTest -j4 > $LOGS/build-red-1.log 2>&1` | 0 | build-red-1.log |
| Run the new test, RED | `./NotePlaybackTest monstroReportsConfiguredReleaseTime > $LOGS/test-red-1.log 2>&1` | 1 | test-red-1.log: `Actual 1.5`, `Expected 4000` |
| Build the test target, fix applied | `CCACHE_TEMPDIR=$TMPDIR cmake --build build --target NotePlaybackTest -j4 > $LOGS/build-green-1.log 2>&1` | 0 | build-green-1.log |
| Run the new test, fix applied | `./NotePlaybackTest monstroReportsConfiguredReleaseTime > $LOGS/test-green-1.log 2>&1` | 0 | test-green-1.log: 3 passed |
| Family run | `ctest -R '^NotePlaybackTest$' --output-on-failure > $LOGS/test-family-green-1.log 2>&1` | 0 | test-family-green-1.log: 1/1 passed |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $LOGS/feature-check-1.log 2>&1` | 0 | RESULT: PASS |

The first RED run and the negative control show the same failure; the first RED was made before the fix existed, the negative control after it was written and reverted.

## Gates

`feature_check.py` printed one table, `RESULT: PASS`, EXIT 0: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures all PASS; complexity and file-length report "no new item in your files".

## Self-check

- The regression test FAILS with the product change reverted and PASSES with it (exit codes): reverted, TEST_EXIT 1 with `Actual 1.5`, `Expected 4000` (test-negative-1.log); restored, TEST_EXIT 0, 3 passed (test-restored-1.log). The first RED run before the fix was also EXIT 1 with the same values (test-red-1.log).
- The test is deterministic: no wall-clock timing, sleeps or races. It injects `e1rel`/`e2rel` through the instrument's saved XML (`restoreState`) and reads `desiredReleaseTimeMs()`, a pure getter; nothing is rendered and no thread is started.
- The fix is at the cause and complete: the increment-to-duration confusion is removed at its only source; `desiredReleaseFrames()` is the only caller, and all its users (applyRelease, InstrumentSoundShaping, Kicker) were checked; the max over both envelopes and the 1.5 ms floor are preserved.
- No collateral damage: the change touches one method of Monstro, no save format, command, limit or check. Loaded projects keep the same settings; only the reported release time changes, and it changes to the value the envelopes were always built from. For a zero release the returned value is unchanged (1.5 ms).
- The verdict is FIXED, so no ALREADY-FIXED or FALSE-POSITIVE evidence is needed.
