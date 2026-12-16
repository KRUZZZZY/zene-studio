FIXED

# Cluster 5511-port — short arpeggio rooms place notes beyond the chord boundary

## Decision and round-3 port

The normal short-room boundary was already fixed on this branch by `4865cb3485`
(cluster 932/4659/48), `714ad9cf83`, `81903b7178` and `cd545f8396`. Round 2
reported that as ALREADY-FIXED; review sent it back because the proof had no
test file added or changed on this branch and because the missing 64-bit
boundary guards from commit `65a35d2def` had not been ported into the current
refactored layout code.

This round ports those guards at the cause in `src/core/ChordProgression.cpp`
and commits the regression test in `tests/src/core/ChordProgressionTest.cpp`:

- `src/core/ChordProgression.cpp:158-181` — `appendNote` computes `space` and
  `clampedLength` in `qint64`, rejects `space < 1`, `startPos < pos`, and
  `clampedLength < 1`, then stores the checked tick position and length.
- `src/core/ChordProgression.cpp:184-199` — `layOutArpeggio` computes
  `start = qint64(pos) + offset` and breaks when `offset >= span` or
  `start > INT32_MAX`, passing the checked start to `appendNote`.
- `src/core/ChordProgression.cpp:205-228` — `layOutBroken` applies the same
  checked `start` and span/INT32_MAX guards to every upper voice while holding
  the chord root for the whole span.
- `include/ChordProgression.h:174-191` states the contract these guards keep:
  every note starts inside the room and no note runs past it.

## Regression test

`tests/src/core/ChordProgressionTest.cpp:347-374`
(`ChordProgressionTest::aShortRoomAtTheLastTickDropsLaterVoices`) covers
`ArpeggioUp`, `ArpeggioDown` and `Broken`:

- direct `layOutChord(keys, INT32_MAX-1, 1)` asserts exactly one note at
  `INT32_MAX-1` of length 1 (`:353-359`, helper `:92-99`);
- `generateNotes` with `start = INT32_MAX-1`, `stepTicks = 1` asserts the same
  for all three patterns (`:361-373`);
- a near-maximum larger room (`layOutChord(keys, start, 1000, ...)`) asserts
  the first note remains at `start` and every emitted note position stays in
  `[start, INT32_MAX]`, with no wrapped early note (`:101-114`).

The test is deterministic: fixed keys `{60, 64, 67}`, fixed tick values
`std::numeric_limits<tick_t>::max() - 1`, room/step values `1` and `1000`, and
no clock, sleep, thread or random state.

## Commands and exit codes (this session)

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/5511-port.r3/logs`.
Builds ran from the worktree; ctest from `build/tests`.

| Step | Exact command | Exit |
|---|---|---:|
| Add regression test, build before guard port | `cmake --build build --target ChordProgressionTest -j4 > <logs>/build-1-red.log 2>&1` | 0 |
| Run new test before guard port | `ctest -R '^ChordProgressionTest$' --output-on-failure > <logs>/test-1-red.log 2>&1` | 0 (pre-existing branch guards already dropped the overflow path; guard port is defense-in-depth) |
| Port 64-bit guards, rebuild `zene` + test | `cmake --build build --target zene ChordProgressionTest -j4 > <logs>/build-2-green.log 2>&1` | 0 |
| GREEN after guard port | `ctest -R '^ChordProgressionTest$' --output-on-failure > <logs>/test-2-green.log 2>&1` | 0 |
| Save product patch and reverse it | `git diff -- src/core/ChordProgression.cpp > <logs>/fix.patch && git apply -R <logs>/fix.patch` | 0 |
| Rebuild reversed guard port | `cmake --build build --target zene ChordProgressionTest -j4 > <logs>/build-3-reverse.log 2>&1` | 0 |
| Run with only new guard port reverted | `ctest -R '^ChordProgressionTest$' --output-on-failure > <logs>/test-3-reverse.log 2>&1` | 0 (older guards at HEAD still protect this path) |
| Create historical-guards-removed proof state | remove `appendNote`/`layOutArpeggio`/`layOutBroken` boundary guards, save diff as `<logs>/unfix-historical.patch` | 0 |
| Rebuild historical defect state | `cmake --build build --target zene ChordProgressionTest -j4 > <logs>/build-4-red.log 2>&1` | 0 |
| **RED proof** (without boundary guards) | `ctest -R '^ChordProgressionTest$' --output-on-failure > <logs>/test-4-red.log 2>&1` | **8** |
| Restore historical-guards state + reapply port | `git apply -R <logs>/unfix-historical.patch && git apply <logs>/fix.patch` | 0 |
| Rebuild restored branch code | `cmake --build build --target zene ChordProgressionTest -j4 > <logs>/build-6-green.log 2>&1` | 0 |
| **GREEN proof** | `ctest -R '^ChordProgressionTest$' --output-on-failure > <logs>/test-5-green.log 2>&1` | **0** |
| Chord family | `ctest -R 'Chord' --output-on-failure > <logs>/test-6-family.log 2>&1` | 0 (7/7 passed) |
| Feature gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > <logs>/gate-1.log 2>&1` | 0 (8/8 rows PASS) |

The RED log shows the new test failing for all three patterns at the last tick
and in the larger-room case, e.g.:

```
FAIL!  : ChordProgressionTest::aShortRoomAtTheLastTickDropsLaterVoices() 'notes.size() == 1u' returned FALSE. (arpeggio_up: 60@2147483646:1/v100 64@2147483647:1/v100 67@0:1/v100)
   Loc: [../../tests/src/core/ChordProgressionTest.cpp(95)]
FAIL!  : ChordProgressionTest::aShortRoomAtTheLastTickDropsLaterVoices() 'note.pos >= start && note.pos <= std::numeric_limits<tick_t>::max()' returned FALSE. (arpeggio_up: 60@2147483646:333/v100 64@0:1/v100 67@0:1/v100)
   Loc: [../../tests/src/core/ChordProgressionTest.cpp(111)]
```

The GREEN log reports `1/1 Test #92: ChordProgressionTest ... Passed`.

## Self-check

- **Regression test fails without the fix and passes with it:** RED EXIT=8
  (`test-4-red.log`) with the boundary guards removed from the layout code;
  GREEN EXIT=0 (`test-5-green.log`) after restoring the branch's guarded code.
  The standard reverse of the new guard port alone (`test-3-reverse.log`) is
  EXIT=0 because the branch already had equivalent offset guards from
  `81903b7178`/`cd545f8396`; the red proof therefore removes all boundary
  guards to reproduce the historical defect the test guards, and the report
  states this explicitly rather than claiming the older guards are absent.
- **Deterministic:** fixed keys, fixed `INT32_MAX-1` start, fixed room/step
  values `1` and `1000`; no wall-clock timing, sleeps, threads or races.
- **Cause and completeness:** `appendNote` (`src/core/ChordProgression.cpp:158-181`),
  `layOutArpeggio` (`:184-199`) and `layOutBroken` (`:205-228`) now all use
  64-bit checked arithmetic; both callers of `layOutChord` (`generateNotes`
  and `ControlCommandsChordWrite.cpp:156`) and all patterns (`Block`,
  `ArpeggioUp`, `ArpeggioDown`, `Broken`) are covered; `Chord` family 7/7
  passes (`test-6-family.log`).
- **No collateral damage:** no file format, schema or saved-data change; notes
  are only dropped when a voice slot is past the room or the last tick, which
  `include/ChordProgression.h:174-191` already promises. Existing tests
  (`thePatternsLayAChordOut`, `layOutChordRespectsItsRoom`,
  `aOneTickStepNeverPlacesANotePastIt`) still pass.
- **Realtime, undo, commands:** pure control-layer note-layout arithmetic; no
  audio-thread path, undo step, command or schema changed.
- **Registration and gates:** `feature_check.py` EXIT=0, all 8 rows PASS
  (`gate-1.log`); changed files are the existing registered product/test files
  plus this report.

## Other findings

- None from this session.
