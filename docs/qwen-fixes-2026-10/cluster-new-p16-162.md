FALSE-POSITIVE

# Cluster new-p16-162 — perform mode's tempo buttons and "fractional" tempos

**Verdict: FALSE-POSITIVE.** The finding says `stepTempo()` snaps a fractional tempo to an integer, so a
press at 120.6 BPM moves the tempo by 1.4 BPM. No fractional tempo can exist in this engine: the song's
tempo is an `IntModel` (`include/Song.h:859`), read through `Song::getTempo()`
(`src/core/Song.cpp:1517-1520`), and the command the buttons call, `transport.set_tempo`, declares
`bpm` as an integer (`src/core/ControlCommandsTransport.cpp:275`) whose schema type refuses a fraction
(`src/core/ControlSchema.cpp:50-53`). The `lround` at `src/gui/PerformView.cpp:500` is therefore the
identity, and each press changes the tempo by exactly the one BPM the label promises. The finding's own
escape clause applies: snapping to integers is the explicit contract here, and it is written down
(`docs/TEMPO-MAP.md:19-21`).

## 1. The finding's premise does not exist, and the code says so

| # | Fact | Evidence (this worktree) |
|---|---|---|
| 1 | The song's tempo is an integer model: `IntModel m_tempoModel;` | `include/Song.h:859` |
| 2 | The property mapped from it is an `int`: `mapPropertyFromModel( int,getTempo,setTempo,m_tempoModel )` | `include/Song.h:87`; `tempoModel()` returns `IntModel&` at `include/Song.h:582-585` |
| 3 | The model is built as an `IntModel` with the engine's bounds | `src/core/Song.cpp:124` (`m_tempoModel( DefaultTempo, MinTempo, MaxTempo, this, tr( "Tempo" ) )`); bounds `include/Song.h:78-80` |
| 4 | `IntModel` is `TypedAutomatableModel<int>`, so its `value()` is an `int` | `include/AutomatableModel.h:773`; `T value(...)` at `:727-734`; `castValue<int>` is `(T)(v)` at `:203-207` |
| 5 | `Song::getTempo()` is that `int` cast to `bpm_t`, so every tempo the UI or a command can read is whole | `src/core/Song.cpp:1517-1520` |
| 6 | PerformView reads that value (nothing else): `m_bpm = transport.value("tempo").toDouble()` from `transport.get_state` | `src/gui/PerformView.cpp:393`; the command writes `song->getTempo()` at `src/core/ControlCommandsTransport.cpp:324` and declares the result integer at `:315` |
| 7 | It displays `lround(m_bpm)` and steps `lround(m_bpm) + step`; with `m_bpm` whole, `lround` changes nothing | `src/gui/PerformView.cpp:395`, `:498-502` |
| 8 | The button's command, `transport.set_tempo`, takes an integer `bpm`, reads it as `int`, and reports an integer | `src/core/ControlCommandsTransport.cpp:275` (`integerProperty(MinTempo, MaxTempo)`), `:277`, `:283` |
| 9 | The schema's `integer` type refuses a fraction (it requires `floor(v) == v`), so a fractional bpm is a typed refusal, never a write | `src/core/ControlSchema.cpp:50-53` |
| 10 | The intended contract is documented: "the transport tempo is **one scalar**: `Song::m_tempoModel` (an `IntModel`), read through `Song::getTempo()`" | `docs/TEMPO-MAP.md:19-21` |
| 11 | The one source of a fractional tempo (an Ableton Link session tempo) is explicitly rounded to the engine's integer | `src/core/LinkSync.cpp:309-322`; `tests/control-link-interop.py:23-24` ("the engine's tempo is an integer"), and 97.5 reaches the engine as 98 at `:154-156` |
| 12 | Save and load both go through the same `IntModel` (`bpm` on the file's `<head>`), so a saved tempo is whole and a fractional one cannot round-trip | `src/core/Song.cpp:2591` (save), `:2194` (load) |

## 2. What the real binary does (observed, not inferred)

`logs/probe-1.log` (`EXIT=0`) — `build/zene` started over `--control-socket` by
`tests/control_socket_harness.py`, then driven with three requests:

```
1 transport.get_state tempo = 140 (JSON type int)
2 transport.set_tempo {bpm: 120.6}         {"error": {"kind": "invalid_args", "message": "bpm: expected integer"}, "id": 2, "ok": false}
3 transport.set_tempo {bpm: 120.4}         {"error": {"kind": "invalid_args", "message": "bpm: expected integer"}, "id": 3, "ok": false}
4 tempo after the two refusals    = 140
6 saved head bpm attribute       = '140'
7 rewrote the file's head bpm to   '120.6'
8 project.open {path: fractional.mmp}      {"id": 6, "ok": true, "result": {..., "tempo": 120, ...}}
9 tempo after opening bpm="120.6"  = 120 (JSON type int)
10 engine tempo == 120.6 ?         NO
```

So the finding's two observed states cannot be produced: a fractional bpm is refused by the command, and a
project file that carries one (`<head bpm="120.6">`) opens at 120 — the `IntModel`'s own value. There is
never a 120.6 to round, and the "+" press at tempo 120 gives 121 in one step, as `PerformViewTest` already
holds (see §4).

## 3. Why the proposed change is not a fix

- **It is the same arithmetic.** `std::lround(x) + 1` and `std::lround(x + 1)` are identical for every
  `x >= 0`; moving the `lround` after the addition changes no result, even in the hypothetical
  fractional case the finding describes.
- **A fractional bpm would be refused, not applied.** To get 121.6 into the model the command's schema
  would have to become a number; today `transport.set_tempo {bpm: 121.6}` is `invalid_args`
  (`ControlSchema.cpp:50-53`; observed in §2), so a button that sent it would silently do nothing — a
  regression, not a fix. Widening the schema is a control-surface contract change (result schema, undo
  inverse `const int previous` at `ControlCommandsTransport.cpp:282`, the Link bridge at
  `LinkSync.cpp:309-322`, the commands snapshot) and not the repair of the reported behaviour.
- **The engine is integer by design.** The tempo is one `IntModel` scalar that every tick↔frame
  conversion reads (`docs/TEMPO-MAP.md:19-23`); the read-back and the display agree with it.

## 4. Test matrix (procedure step 3)

| Path | What governs it | State after this cluster |
|---|---|---|
| Normal path — a whole-BPM tempo, one press of Up/Down | `PerformView.cpp:500` → `transport.set_tempo` | Unchanged; the existing `PerformViewTest::theTempoButtonsAreUndoableSteps` ran and passed: 120 → 121, `control.undo` → 120, Down → 119 (`test-1.log`, `EXIT=0`) |
| Failure path — a fractional bpm submitted to the command | `ControlSchema.cpp:50-53` | Observed refusal `invalid_args` "bpm: expected integer" for 120.6 and 120.4; the tempo stayed 140 (`probe-1.log`) |
| Exhaustion path — the range ends | `std::clamp(..., 10, 999)` at `PerformView.cpp:500` and the schema's `MinTempo..MaxTempo` | Unchanged and consistent; I did not exercise the ends in this session (no product change) |
| Reconfiguration path — a project saved and reopened with a fractional `bpm` | `Song.cpp:2591` / `:2194` through the `IntModel` | Observed: `<head bpm="120.6">` loads as tempo 120 (`probe-1.log`) |
| Audio-thread constraints | `stepTempo` is GUI-thread code and only invokes a registered command | No product line changed, so nothing new allocates, locks, waits or logs on the render path |
| Supported-platform build (Qt 5.15/6, MSVC, macOS) | no product change | No Qt API added, no header touched, no extra rebuild obligation |

## 5. Commands run, with exit codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-162.r1/logs/` (`LOGS`). Worktree `WT`:
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-162`.

| Step | Exact command | Exit |
|---|---|---|
| Gates, baseline | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py WT > LOGS/gate-1.log 2>&1; echo EXIT=$?` | **0** — `RESULT: PASS`, every row PASS (`gate-1.log`) |
| Build the pin | `cmake --build WT/build --target PerformViewTest -j4 > LOGS/build-1.log 2>&1; echo EXIT=$? >> LOGS/build-1.log` | **0** — `[100%] Built target PerformViewTest` |
| Run it from `build/tests` | `ctest -R "^PerformViewTest$" --output-on-failure > LOGS/test-1.log 2>&1; echo EXIT=$? >> LOGS/test-1.log` | **0** — `1/1 Test #653: PerformViewTest ... Passed`, `100% tests passed out of 1` |
| End to end, real binary | `python3 LOGS/probe-fractional-tempo.py > LOGS/probe-1.log 2>&1; echo EXIT=$? >> LOGS/probe-1.log` | **0** — the transcript in §2 |
| Gates, with this report in the tree | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py WT > LOGS/gate-2.log 2>&1; echo EXIT=$?` | **0** — `RESULT: PASS` (`gate-2.log`) |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py WT new-p16-162 > LOGS/submit-check-1.log 2>&1; echo EXIT=$?` | **0** — five PASS rows, `RESULT: PASS - submit` (`submit-check-1.log`) |

Product code changed by this cluster: **none**. The report is the only file added, so there is no
red/green pair to show: a FALSE-POSITIVE has no fix to revert, and `submit_check.py` accepts a
claim-only closure for this verdict.

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it."** There is no
  product change (verdict FALSE-POSITIVE), so there is nothing to revert. The behaviour the finding
  names is already pinned by `PerformViewTest::theTempoButtonsAreUndoableSteps`
  (`tests/src/gui/PerformViewTest.cpp:285-306`), which I rebuilt and ran: `test-1.log`, `EXIT=0`,
  120 → 121 with a click on `view->tempoUpButton()`, `control.undo` → 120, Down → 119. An added test
  would restate that pin.
- **"The test is deterministic: no wall-clock timing, sleeps or races."** I added no test. The existing
  slot uses fixed integer tempos and a real mouse click; it does contain a pre-existing
  `QTest::qWait(50)` after `control.undo` because that undo is a Song checkpoint that remakes the track
  views from a queued call — pre-existing, not added here. My probe drives the real binary with bounded
  reads (`control_socket_harness`); it is evidence, not a test in the suite.
- **"The fix is at the cause and complete: every caller and sibling checked."** There is no fix. I walked
  the whole path: `stepTempo`'s only callers are the two buttons (`PerformView.cpp:172`, `:176`); the
  label rounds the same integral `m_bpm` (`:395`); the command's schema, handler and undo inverse are
  integer-typed (`ControlCommandsTransport.cpp:275-295`); the schema's `integer` type refuses fractions
  (`ControlSchema.cpp:50-53`); the engine's tempo is an `IntModel` (`Song.h:87`, `:859`;
  `Song.cpp:1517-1520`); save and load use that model (`Song.cpp:2591`, `:2194`); and the one external
  fractional source is rounded to it (`LinkSync.cpp:309-322`). All agree on whole BPM.
- **"No collateral damage: old projects and saved data still load as before."** Nothing was changed. The
  observed load of a hand-written fractional `bpm` (120.6 → 120) is the `IntModel` contract that has
  always applied, not a new limit.
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract
  that shows it."** §1 items 1-12 and §2: `include/Song.h:87`, `:582-585`, `:859`;
  `include/AutomatableModel.h:203-207`, `:727-734`, `:773`; `src/core/Song.cpp:124`, `:1517-1520`,
  `:2194`, `:2591`; `src/gui/PerformView.cpp:393`, `:395`, `:498-502`;
  `src/core/ControlCommandsTransport.cpp:275`, `:283`, `:315`, `:324`;
  `src/core/ControlSchema.cpp:50-53`; `src/core/LinkSync.cpp:309-322`; `docs/TEMPO-MAP.md:19-21`;
  `tests/control-link-interop.py:23-24`. The observed refusals and the fractional project file are in
  `probe-1.log` (§2).
- **Realtime / undo / commands.** No product line changed: nothing on the audio thread, no undo step
  added, no control command added or edited, so `ControlCommandsSnapshot` does not move and
  `tools/mcp-zene-control/zene_control/commands_snapshot.json` is untouched.
- **Registration and gates.** No source file was added or changed (`docs/` only), so
  `tests/fork-sources.txt` and `tests/upstream-modifications.txt` need no entry. `feature_check.py` is
  `RESULT: PASS`, exit 0.

## Other findings

- `Song::loadSettings` silently truncates a hand-edited fractional `<head bpm="120.6">` to 120
  (`Song.cpp:2194` into the `IntModel`; observed in §2). That is the model's long-standing integer
  contract and is not this finding, which is about the buttons. If the team wants a refusal or a notice
  on a fractional bpm in a project file, that is a separate finding with its own decision.
- Making the tempo fractional would be a contract change, not a bug fix: it needs a `FloatModel` tempo,
  a number `bpm` schema on `transport.set_tempo` (and its integer result schema and integer undo
  inverse), the Link bridge's rounding revisited, the commands snapshot regenerated and every consumer of
  `Song::getTempo()`/`tempoModel()` re-checked. I did not start it.
