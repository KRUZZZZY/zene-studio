FIXED

new-p18-61: Irregular meter input can spill into the next beat (`src/core/MusicalTime.cpp`)

Verdict: the finding is REAL, and it is fixed at the cause. The bars|beats parser bounded the
sixteenth field and the tick remainder separately but never checked their combined offset against
the beat it selects, so in a meter that does not divide a bar evenly the text named one beat and
landed in the next.

## Evidence

**The parser.** `barsBeatsFrom()` (`src/core/MusicalTime.cpp:255-281`) validates each field on its
own: bar `:265`, beat `:266`, sixteenth `:267` (`base .. sixteenths-1+base`), tick remainder `:271`
(`0 .. perSixteenth-1`). Before this change it then added the four together at what was the
finding's line 268 and returned it — no check on `(sixteenth - base) * perSixteenth + rest` against
the beat. The combined assignment is now `:279`, guarded by `:277-278`.

**The contract.** `include/MusicalTime.h:41-42`: a position reads "bar.beat.sixteenth … and ".tick"
after it when it is not on a sixteenth, **so the text typed back is the same tick**. The emitter it
must round-trip against is `split()` (`src/core/MusicalTime.cpp:84-94`), which never places a
subdivision outside its beat: `:89-90` pick the beat and keep `inBeat` inside it, and `:73-75`
documents the one exception — a denominator that does not divide 192 leaves a bar a tick or two
longer than its whole beats, and those ticks belong to the **last** beat. So an accepted offset
`>=` the selected beat's real length is, by construction, text that does not read back as itself.

**Reproduction (the meter the finding names).** 5/7: `ticksPerBar = 192 * 5 / 7 = 137`
(`include/TimePos.h:149`, `include/Song.h:251-253`), so `perBeat = 137 / 5 = 27`,
`perSixteenth = 27 / 4 = 6`, `sixteenths = ceil(27/6) = 5` (`src/core/MusicalTime.cpp:65-69`).
`"1.1.5.5"` is `(5-1)*6 + 5 = 29`, two ticks past beat 0's 27. `split(29)` is beat 1, `inBeat` 2,
sixteenth 0, rest 2 — printed `"1.2.1.2"`. The regression test pins both halves in the same run:
`positionText(29, 0, Format::BarsBeats) == "1.2.1.2"` (`tests/src/core/RecordingPassTest.cpp:339`)
and `!positionFromText("1.1.5.5")` (`:341`). The pre-fix run failed on `:341` with
`'!positionFromText(QStringLiteral("1.1.5.5"), &tick)' returned FALSE`, so the run reached `:339`
and the finding's format is confirmed, not assumed.

## The fix

- `beatLength()` (`src/core/MusicalTime.cpp:96-101`): the ticks the beat at an index really spans —
  `perBeat`, except the last beat, which also holds a bar's remainder, exactly what `split()` emits.
- `barsBeatsFrom()` (`src/core/MusicalTime.cpp:275-278`): the combined offset
  `(sixteenth - base) * perSixteenth + rest` is rejected when it is not below that length.

`spanFrom()` (`:284-297`) is the only caller of `barsBeatsFrom()`, and both public entry points go
through it — `positionFromText()` (base 1, `:365`) and `lengthFromText()` (base 0, `:370`) — so
positions and lengths are both covered by the one check (the test asserts the length case too,
`:342`). No header changed, no new control command, undo untouched, no audio-thread path touched
(`include/MusicalTime.h:46` — "Called on the UI thread only").

## Test matrix

| Path | Case | Assertion |
| --- | --- | --- |
| normal | a subdivision inside the beat | `positionFromText("1.1.5.2") == 26` (`:343`) |
| failure | a subdivision past the beat | `!positionFromText("1.1.5.5")` (`:341`), `!lengthFromText("0.0.4.5")` (`:342`) |
| exhaustion / edge | the bar's leftover tick still belongs to the last beat | `positionText(136) == "1.5.5.4"` and it parses back to 136 (`:344-345`) |
| round trip | every position the formatter emits | all 274 ticks of two 5/7 bars parse back to themselves (`:346-351`) |
| reconfiguration | meter 5/7 → 4/4 | set through `MeterModel`, restored by `qScopeGuard` (`:332-335`); the 4/4 cases in the same suite still pass |
| audio thread | not on the audio path | UI-thread only (`include/MusicalTime.h:46`); the change is integer arithmetic, no allocation, lock, log or signal added |
| platform | Qt 5.15 / Qt 6, MSVC | no Qt-6-only API, no `std::filesystem`, no header change, so no other target rebuilds; `<QScopeGuard>` (Qt 5.12+) is already used by other tests (`tests/src/core/TelemetryTest.cpp:49`) |

## Callers and siblings

The parser is reached from five GUI call sites, and every one of them treats `false` as "keep the
old value / show invalid", so the new rejection uses the existing invalid-input path and never
writes a partial value: `src/gui/ItemListPanel.cpp:108,112` (returns false, value untouched),
`src/gui/TakeLanesPanel.cpp:78,85` (`valueFromText` keeps `value()` on failure, `validate` →
`Intermediate`), `src/gui/SampleRangeFields.cpp:136,141`, `src/gui/shell/InspectorClipFields.cpp:74,212,251,287`
(`invalidEdit()`), `src/gui/shell/TransportReadouts.cpp:319,403`.

Siblings checked and left alone: the emitter `split()`/`barsBeatsText()` (unchanged — its output is
now accepted by construction, which the round-trip loop proves), and the other units in `spanFrom()`
(`ticksFrom`, `decimalBarsFrom`, `secondsFrom`) which have no beat subdivisions. The wider type is
`tick_t` (`include/LmmsTypes.h`), 32-bit; the products stay small (`sixteenths * perSixteenth <=
perBeat + perSixteenth <= 6144 + 1536` because `perBar <= 192 * 32 / 1`), so nothing can overflow.

**Collateral damage.** In 4/4 the last beat is exactly `perBeat` (`192 = 4 * 48`), so `beatLength()`
is `perBeat` for every beat and the new check can only reject what `split()` never emits: the 4/4
cases in this suite (`"2.2.2.2"`, `"1.1.1.11"`, `"1.1.4.12"`, `"0.0.0.12"`) are unchanged. Saved
data is untouched: `MusicalTime` is a text format for UI fields and commands, it writes no
project XML, so old projects load and render exactly as before. The four other test suites that
include the header (`ItemListPanelTest`, `CanvasKeyboardTest`, `DevicePanelTest`,
`TakeLanesPanelTest`) were built and run against this change and pass.

## Commands and exit codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-61.r1/logs/`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| RED build | `cmake --build build --target RecordingPassTest zene -j4` | 0 | `build-1-red.log` |
| RED test | `cd build/tests && ctest -R '^RecordingPassTest$' --output-on-failure` | 8 — `FAIL! : RecordingPassTest::aSubdivisionStaysInsideItsBeat() '!positionFromText(QStringLiteral("1.1.5.5"), &tick)' returned FALSE`; `Totals: 16 passed, 1 failed` | `test-1-red.log` |
| GREEN build | `cmake --build build --target RecordingPassTest zene -j4` | 0 | `build-2-green.log` |
| GREEN test | `cd build/tests && ctest -R '^RecordingPassTest$' --output-on-failure` | 0 — `100% tests passed out of 1` | `test-2-green.log` |
| collateral build | `cmake --build build --target ItemListPanelTest CanvasKeyboardTest DevicePanelTest TakeLanesPanelTest -j4` | 0 | `build-3-collateral.log` |
| collateral test | `cd build/tests && ctest -R 'ItemListPanelTest|CanvasKeyboardTest|DevicePanelTest|TakeLanesPanelTest' --output-on-failure` | 0 — `100% tests passed out of 4` | `test-3-collateral.log` |
| 4b diff | `git diff -- src/core/MusicalTime.cpp > …/logs/fix.patch` | 0 | `fix.patch` |
| 4b revert | `git apply -R …/logs/fix.patch` | 0 | |
| 4b build (no fix) | `cmake --build build --target RecordingPassTest zene -j4` | 0 | `build-5-red-final.log` |
| 4b test (no fix) | `cd build/tests && ctest -R '^RecordingPassTest$' --output-on-failure` | 8 — the same `returned FALSE` failure, `Totals: 16 passed, 1 failed` | `test-5-red-final.log` |
| 4b restore | `git apply …/logs/fix.patch` | 0 | |
| 4b build (fix) | `cmake --build build --target RecordingPassTest zene -j4` | 0 | `build-6-green-final.log` |
| 4b test (fix) | `cd build/tests && ctest -R '^RecordingPassTest$' --output-on-failure` | 0 — `1/1 Test #294: RecordingPassTest … Passed` | `test-6-green-final.log` |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 — 8 rows PASS, `RESULT: PASS` | `gates-1.log`, `gates-2.log` |
| pre-submit | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p18-61` | 0 — see Self-check | `submit-check-1.log` |

An earlier identical RED/GREEN pair (`build-4b-revert.log`, `test-4b-revert.log` EXIT=8,
`build-4b-restore.log`, `test-4b-restore.log` EXIT=0) was run before the `positionText(29)`
assertion was added to the test; the pair above is the one for the committed test. `git diff --
src/core/MusicalTime.cpp` is byte-identical to `fix.patch` (`cmp` EXIT=0), so the collateral runs
above were made against the product change that is committed.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted with
   `git apply -R` (EXIT 0), rebuilt (EXIT 0), `ctest` EXIT **8** with
   `FAIL! : RecordingPassTest::aSubdivisionStaysInsideItsBeat() '!positionFromText(QStringLiteral("1.1.5.5"), &tick)' returned FALSE`
   (`test-5-red-final.log`). Restored with `git apply` (EXIT 0), rebuilt (EXIT 0), `ctest` EXIT **0**,
   `1/1 Test #294 … Passed` (`test-6-green-final.log`).
2. **Deterministic.** No wall-clock, sleep, timer or thread. The only input is the song meter, set
   to 5/7 through `MeterModel` and restored by `qScopeGuard` (`tests/src/core/RecordingPassTest.cpp:332-335`);
   the test asserts `ticksPerBar() == 137` (`:336`) so the 5/7 path is provably the one exercised,
   and all positions are fixed integers. No injected timestamps are needed: the parser is pure.
3. **Fix at the cause and complete.** `barsBeatsFrom()` is the only bars|beats text parser in the
   tree, and both public entry points reach it through `spanFrom()`; both are tested (`:341-342`).
   The bound mirrors the emitter (`split()`'s last-beat remainder rule) instead of inventing a
   tighter limit, so formatter output always parses (274-tick round-trip loop, `:346-351`). Every
   caller is listed above and none is inconsistent.
4. **No collateral damage.** The check can only reject text `split()` never emits; in 4/4 it is
   provably identical to the old behaviour (last beat length == `perBeat`). No save/load format,
   command id, undo journal or audio-thread code changed. The other four suites that include the
   header pass (`test-3-collateral.log`). It does not reject the last beat's longer length — that
   is asserted explicitly (`:344-345`), which is the case a naive `offset < perBeat` check would
   have broken.
5. **Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE**, so there is no "not real" claim to
   defend; the code that makes it real is `src/core/MusicalTime.cpp:265-271` + `:279` (old
   behaviour) against `include/MusicalTime.h:41-42` and `src/core/MusicalTime.cpp:84-94` (contract
   and emitter), with the pre-fix failure above as the reproduction.
6. **Not checked (said plainly).** No whole-tree build and no full `ctest` run; the lane builds
   `-j4` and the change is confined to one translation unit plus one test. No GUI harness run: the
   diff touches no `src/gui` file (the GUI behaviour change is the parser's, exercised through the
   four GUI suites above). TSan does not run on this box and nothing concurrent was changed.

## Other findings

- Pre-existing and untouched: in a meter where a bar's remainder is wider than the last sixteenth
  (`perBeat` 5, `perSixteenth` 1, e.g. 3 beats of a 17-tick bar), `split()`
  (`src/core/MusicalTime.cpp:91-92`) clamps the sixteenth and emits a remainder `>= perSixteenth`,
  which the parser rejects at `:271` — that tick cannot be typed back as itself. It is a separate
  defect from this one (the remainder bound, not the beat bound) and fixing it here would widen the
  diff beyond the finding.
- `ctest --test-dir build/tests` is refused by the build guard (`bunny-guard: run ctest from
  <lane>/build/tests`, EXIT 97); every ctest in the table above was run from `build/tests`.
