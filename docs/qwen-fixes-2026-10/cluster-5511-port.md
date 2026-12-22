FIXED

# Cluster 5511-port — short arpeggio rooms place notes beyond the chord boundary

## Decision and fix

Normal short-room overflow was already fixed on this branch by `4865cb3485`
(clusters 932/4659/48), `714ad9cf83`, `81903b7178` and `cd545f8396`. Round 3
ported the 64-bit boundary guards from `65a35d2def`; review then showed the
committed regression still passed when that guard-only product diff was
reversed, because the older guards already dropped the wrapped starts.

Round 4 fixes the remaining observable boundary defect and makes the product
diff itself testable: a note whose room runs past the last representable tick
could still store a **length** that wraps its end past `INT32_MAX`
(`appendNote` clamped only to `space`, not to the remaining tick range).
`src/core/ChordProgression.cpp:158-185` now:

- computes `space` and the clamped length in `qint64` and rejects
  `space < 1`, `startPos < pos`, or a clamped length below 1
  (`:165-178`);
- clamps the note length to what the last tick can hold:
  `maxLength = INT32_MAX - startPos`, then
  `clampedLength = min(length, space, maxLength)` (`:173-178`), so a
  near-maximum room can never wrap a note's `pos + length` past the tick
  range.

The same 64-bit guards remain in `layOutArpeggio`
(`src/core/ChordProgression.cpp:188-203`, `start > INT32_MAX` break at `:199`)
and `layOutBroken` (`:209-232`, held root plus checked upper-voice starts at
`:225-229`). The contract is `include/ChordProgression.h:174-191`: every note
starts inside the room and no note runs past it.

## Regression test

`tests/src/core/ChordProgressionTest.cpp:347-374`
(`ChordProgressionTest::aShortRoomAtTheLastTickDropsLaterVoices`) preserves
the round-3 assertions and adds the end-bound assertion in
`verifyNearMaxRoomDoesNotWrap` (`:103-117`, assertion at `:113-115`). It covers
`ArpeggioUp`, `ArpeggioDown` and `Broken`:

- direct `layOutChord(keys, INT32_MAX-1, 1)` gives exactly one note at
  `INT32_MAX-1` of length 1 (`:353-359`, helper `:92-99`);
- `generateNotes` with `start = INT32_MAX-1`, `stepTicks = 1` gives the same
  for all three patterns (`:361-373`);
- the near-maximum larger room `layOutChord(keys, start, 1000, ...)` asserts
  every note starts in `[start, INT32_MAX]` and its end
  `pos + length <= INT32_MAX` (`:101-117`), which is exactly what fails when
  the product diff from `8eb749029c` is reversed.

The test is deterministic: fixed keys `{60, 64, 67}`, fixed start
`std::numeric_limits<tick_t>::max() - 1`, fixed room/step values `1` and
`1000`, with no clock, sleep, thread or random state.

## Commands and exit codes (this session)

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/5511-port.r4/logs`.
Builds ran from the worktree; ctest from `build/tests`.

| Step | Exact command | Exit |
|---|---|---:|
| Add end-bound assertion, build before clamp | `cmake --build build --target ChordProgressionTest -j4 > <logs>/build-1-red.log 2>&1` | 0 |
| RED before the clamp fix | `ctest -R '^ChordProgressionTest$' --output-on-failure > <logs>/test-1-red.log 2>&1` | **8** |
| Add the length clamp, rebuild `zene` + test | `cmake --build build --target zene ChordProgressionTest -j4 > <logs>/build-2-green.log 2>&1` | 0 |
| GREEN with the clamp | `ctest -R '^ChordProgressionTest$' --output-on-failure > <logs>/test-2-green.log 2>&1` | **0** |
| Save product diff from base `8eb749029c` and reverse only it | `git diff 8eb749029c940529d4488fe42b182b4b0268c5eb -- src/core/ChordProgression.cpp > <logs>/fix.patch && git apply -R <logs>/fix.patch` | 0 |
| Rebuild with only product diff reversed | `cmake --build build --target zene ChordProgressionTest -j4 > <logs>/build-3-red-base.log 2>&1` | 0 |
| **RED with only product diff reversed** | `ctest -R '^ChordProgressionTest$' --output-on-failure > <logs>/test-3-red-base.log 2>&1` | **8** |
| Restore the product diff | `git apply <logs>/fix.patch` | 0 |
| Rebuild restored product code | `cmake --build build --target zene ChordProgressionTest -j4 > <logs>/build-4-green-restored.log 2>&1` | 0 |
| **GREEN with the product code restored** | `ctest -R '^ChordProgressionTest$' --output-on-failure > <logs>/test-4-green-restored.log 2>&1` | **0** |
| Chord family | `ctest -R 'Chord' --output-on-failure > <logs>/test-5-family.log 2>&1` | 0 (7/7 passed) |
| Feature gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > <logs>/gate-1.log 2>&1` | 0 (8/8 rows PASS) |

The RED proof with only the product diff from `8eb749029c` reversed shows all
three patterns failing the end-bound assertion:

```
FAIL!  : ChordProgressionTest::aShortRoomAtTheLastTickDropsLaterVoices() 'static_cast<qint64>(note.pos) + note.length <= static_cast<qint64>(std::numeric_limits<tick_t>::max())' returned FALSE. (arpeggio_up: 60@2147483646:333/v100)
   Loc: [../../tests/src/core/ChordProgressionTest.cpp(113)]
FAIL!  : ChordProgressionTest::aShortRoomAtTheLastTickDropsLaterVoices() ... (arpeggio_down: 67@2147483646:333/v100)
FAIL!  : ChordProgressionTest::aShortRoomAtTheLastTickDropsLaterVoices() ... (broken: 60@2147483646:1000/v100)
Totals: 18 passed, 1 failed, 0 skipped, 0 blacklisted
```

No pre-existing guard was removed in that red run: `fix.patch` is the complete
diff from `8eb749029c` of `src/core/ChordProgression.cpp`, and `git apply -R`
restores that base product version while the test file and all existing tests
stay untouched. The restored run reports `1/1 Test #94: ChordProgressionTest
... Passed`.

## Self-check

- **Regression test fails with the product diff reversed and passes restored:**
  RED EXIT=8 (`test-3-red-base.log`) after `git apply -R` of
  `git diff 8eb749029c -- src/core/ChordProgression.cpp > logs/fix.patch`;
  GREEN EXIT=0 (`test-4-green-restored.log`) after `git apply logs/fix.patch`
  and rebuild. The initial pre-clamp RED is also recorded
  (`test-1-red.log`, EXIT=8).
- **Deterministic:** fixed keys, fixed `INT32_MAX-1` start, fixed room/step
  values `1` and `1000`; no wall-clock timing, sleeps, threads or races.
- **Cause and completeness:** `appendNote` (`src/core/ChordProgression.cpp:158-185`)
  clamps both start room and end tick range in `qint64`;
  `layOutArpeggio` (`:188-203`) and `layOutBroken` (`:209-232`) break before
  any start past `INT32_MAX`; both `layOutChord` callers (`generateNotes` and
  `ControlCommandsChordWrite.cpp:156`) and all patterns are covered; `Chord`
  family 7/7 passes (`test-5-family.log`).
- **No collateral damage:** no file format, schema or saved-data change;
  existing assertions and tests are preserved, and normal rooms are unchanged
  because `maxLength` only binds when `startPos + length` would exceed
  `INT32_MAX`.
- **Realtime, undo, commands:** pure control-layer note-layout arithmetic; no
  audio-thread path, undo step, command or schema changed.
- **Registration and gates:** `feature_check.py` EXIT=0, all 8 rows PASS
  (`gate-1.log`); changed files are the existing registered product/test files
  plus this report. The pre-existing untracked `Testing/` directory was left
  untouched.

## Other findings

- None from this session.
