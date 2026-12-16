ALREADY-FIXED

# Cluster 5511-port — short arpeggio rooms place notes beyond the chord boundary

## Decision

**ALREADY-FIXED on this branch.** The reported defect — a short chord `room`
causing `layOutChord`'s arpeggio (and broken) patterns to emit notes starting
outside or running past the chord boundary — is already fixed in the current
tree. The historical fix was committed as `4865cb3485` ("fix(chord): arpeggio
notes no longer spill past a step too short for them", Luna clusters 932 / 4659
/ 48; see `docs/bunny-fixes-2026-10-05/theory/batch-01.md`), and later
in-branch commits layered the same boundary guard into both arpeggio and broken
layouts and made the offset arithmetic overflow-safe (`714ad9cf83`,
`81903b7178`, and the broken-pattern root work `cd545f8396` / `f95b353ff4`).
This session verified the current code and re-proved the covering regression
test red/green live, below.

## Code evidence (read this session, current line numbers)

The contract is stated in `include/ChordProgression.h:174-191`:
`layOutChord(keys, pos, room, ...)` — "every note starts inside that window and
no note runs past it, so a chord can never overlap the next one."

The current implementation enforces it at the single note choke point and at
both arpeggiating layouts:

- `src/core/ChordProgression.cpp:158-174` — `appendNote` computes
  `space = span - (startPos - pos)`, returns without emitting when
  `space < 1` (`:166`), and clamps `length` to `space` (`:167`). The old
  historical code instead clamped `length` up to `1` and emitted past the span.
- `src/core/ChordProgression.cpp:177-190` — `layOutArpeggio` sizes the slot and
  computes each voice offset in `qint64` (`:185`), then breaks once
  `offset >= span` (`:186`) before adding it to `pos` (`:188`).
- `src/core/ChordProgression.cpp:196-217` — `layOutBroken` holds the root for
  the whole span and applies the same `qint64` offset bound
  (`:212-214`) to every upper tone.
- `src/core/ChordProgression.cpp:473-495` — `layOutChord` rejects
  `room <= 0` (`:476`) and routes `Block`, `Broken`, and both arpeggio
  directions through these helpers (`:479-494`).

The covering regression test already exists in the tree:
`tests/src/core/ChordProgressionTest.cpp:270-318`
(`ChordProgressionTest::aOneTickStepNeverPlacesANotePastIt`). It asserts for
`ArpeggioUp`, `ArpeggioDown`, and `Broken` that every note starts in `[10, 11)`
and ends at or before `11` (`:276-291`), then drives the same rule through
`generateNotes` over four one-tick steps (`:293-306`) and the `INT32_MAX`
end-of-tick case (`:308-317`). The later zero-room case is covered by
`layOutChordRespectsItsRoom` (`:664-698`).

## Test matrix

| Path | Case | Coverage |
|---|---|---|
| normal | block / arpeggio / broken in ordinary room (20 ticks) | `layOutChordRespectsItsRoom` (`tests/src/core/ChordProgressionTest.cpp:666-698`) |
| failure | one-tick room with a 3-tone chord, all patterns | `aOneTickStepNeverPlacesANotePastIt` (`:274-291`) |
| walk / short steps | four 1-tick steps via `generateNotes` | same test (`:293-306`) |
| exhaustion | last tick near `INT32_MAX`; voices past room dropped | same test (`:308-317`) |
| zero / degenerate | empty chord, zero room | `layOutChordRespectsItsRoom` (`:691-697`) |
| reconfiguration / header | broken-pattern root after inversion and top of MIDI range | `aSeededInversionHoldsTheChordRoot` (`:592-634`), `anInversionAtTheTopOfTheKeyboardStillHoldsTheRoot` (`:642-662`) |
| audio thread | none | `ChordProgression` is control-layer engine code; not on the render path |
| platform | Qt 5.15 / MSVC | existing C++20 / Qt code only; no platform-specific API |

The tests are deterministic: fixed request fields and keys, no clock, sleeps,
threads, or random devices.

## Commands and exit codes (this session)

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/5511-port.r2/logs`.
Build commands ran from the worktree; ctest commands from `build/tests`.

| Step | Exact command | Exit |
|---|---|---:|
| Initial build | `cmake --build build --target ChordProgressionTest -j4 > <logs>/build-1.log 2>&1` | 0 |
| Initial GREEN | `ctest -R '^ChordProgressionTest$' --output-on-failure > <logs>/test-1.log 2>&1` | 0 |
| Historical hunk patch check | `git diff 4865cb3485^ 4865cb3485 -- src/core/ChordProgression.cpp > <logs>/unfix.patch && git apply --check -R <logs>/unfix.patch` | 0 |
| Revert only `4865cb3485`'s hunk + build | `git apply -R <logs>/unfix.patch && cmake --build build --target zene ChordProgressionTest -j4 > <logs>/build-2-red.log 2>&1` | 0 |
| Run with only that hunk reverted | `ctest -R '^ChordProgressionTest$' --output-on-failure > <logs>/test-2-red.log 2>&1` | 0 (later `81903b7178`/`cd545f8396` guards still protect; see below) |
| Restore | `git apply <logs>/unfix.patch` | 0 |
| Temporarily reintroduce the historical short-room defect (remove the `space < 1` guard and restore the `length < 1` floor in `appendNote`, and remove the `offset >= span` guards in `layOutArpeggio`/`layOutBroken`; diff saved as `<logs>/unfix2.patch`) + build | `cmake --build build --target zene ChordProgressionTest -j4 > <logs>/build-3-red.log 2>&1` | 0 |
| **RED** | `ctest -R '^ChordProgressionTest$' --output-on-failure > <logs>/test-3-red.log 2>&1` | **8** |
| Restore branch code + build | `git apply -R <logs>/unfix2.patch && cmake --build build --target zene ChordProgressionTest -j4 > <logs>/build-4-green.log 2>&1` | 0 |
| **GREEN** | `ctest -R '^ChordProgressionTest$' --output-on-failure > <logs>/test-4-green.log 2>&1` | **0** |
| First family run (5 test binaries not built yet) | `ctest -R 'Chord' --output-on-failure > <logs>/test-5-family.log 2>&1` | 8 (`Not Run`, missing executables) |
| Build missing family binaries | `cmake --build build --target ChordTrackTest ChordDetectTest ControlChordCommandsTest ControlChordWriteTest ChordProgressionPanelTest -j4 > <logs>/build-5-family.log 2>&1` | 0 |
| Family GREEN | `ctest -R 'Chord' --output-on-failure > <logs>/test-6-family.log 2>&1` | 0 (7/7 passed) |
| Feature gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > <logs>/gate-1.log 2>&1` | 0 (8/8 rows PASS) |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> 5511-port > <logs>/submit-1.log 2>&1` | 0 (5/5 rows PASS; ASK items answered below) |

`test-3-red.log` shows the regression test catching the defect:

```
FAIL!  : ChordProgressionTest::aOneTickStepNeverPlacesANotePastIt() 'note.pos >= 10 && note.pos < 11' returned FALSE. (arpeggio_up: key 64 at 11 for 1)
   Loc: [../../tests/src/core/ChordProgressionTest.cpp(286)]
1/1 Test #91: ChordProgressionTest .............***Failed
```

`test-4-green.log` shows `1/1 Test #91: ChordProgressionTest ... Passed`.
The intermediate `test-2-red.log` stayed green because reverting only the
oldest hunk leaves the newer `offset >= span` guards intact; the second
temporary revert removed all three boundary guards to reproduce the historical
behaviour. The branch code was restored and `git status --short` is clean
before the report-only commit.

## Self-check

- **Decision with evidence:** ALREADY-FIXED; code references above with current
  line numbers, plus commits `4865cb3485`, `714ad9cf83`, `81903b7178`,
  `cd545f8396`, `f95b353ff4` and the existing report
  `docs/bunny-fixes-2026-10-05/theory/batch-01.md` (clusters 932 / 4659 / 48).
- **Regression test fails without the fix and passes with it:** live RED
  EXIT=8 (`test-3-red.log`, failure quoted above) with the historical defect
  temporarily reintroduced; restored branch code GREEN EXIT=0
  (`test-4-green.log`, 1/1). The working tree was clean before and after.
- **Deterministic:** fixed keys, request fields, and positions; no wall clock,
  sleeps, threads, or random devices.
- **Cause and completeness:** the boundary is enforced at `appendNote`
  (`src/core/ChordProgression.cpp:166-167`) and at both arpeggio layouts
  (`:185-188`, `:212-214`), covering every caller of `layOutChord`
  (`generateNotes` and `ControlCommandsChordWrite.cpp:156`) and every sibling
  pattern (`Block`, `ArpeggioUp`, `ArpeggioDown`, `Broken`). No product code
  was changed by this job.
- **No collateral damage:** only the report file is added; old projects and
  saved data load exactly as before.
- **Realtime, undo, commands:** no audio-thread path, undo step, command, or
  schema changed.
- **Registration and gates:** `feature_check.py` EXIT=0, all 8 rows PASS
  (`gate-1.log`); this branch's changes are report-only.
- **Completion check:** `submit_check.py` EXIT=0 (`submit-1.log`): 5/5 rows
  PASS (`commits on the branch`, `working tree clean`, `report`, `tests added
  or changed - claim-only closure: independent QA must verify its cited
  code/contract`, `gates (feature_check.py)`). Every ASK item above is
  answered with the RED/GREEN exits (`test-3-red.log` EXIT=8, `test-4-green.log`
  EXIT=0), the injected deterministic values, the caller/sibling list, the
  report-only no-collateral-damage change, and the ALREADY-FIXED file:line
  references.

## Other findings

- None from this session. The first family run failed only because five test
  executables had not been built in this worktree; after building them the
  whole `Chord` family passed 7/7.
