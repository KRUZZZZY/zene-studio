FIXED

# Cluster 5183-port — Malformed trigger text follows track zero

Port of the accepted `bugs/qwen-5183` fix (`2ef1fa85db`, base `23cd3568d9`) to this
line (`8e48d6bd35`, `050/m0-train-62`). The defect is present here unchanged, so the
finding is REAL and the port re-applies the fix by hand (no merge, no cherry-pick).
Two gate constraints on this line forced a different shape for the same fix; both are
shown below with their evidence.

## Decision: REAL (this line)

`src/core/ModulationLayer.cpp`, the modulation layer's project reader, at
`8e48d6bd35:src/core/ModulationLayer.cpp:175`:

```cpp
source.triggerTrack = std::max(-1, element.attribute(QStringLiteral("trigger"), QStringLiteral("-1")).toInt());
```

`QString::toInt()` without its `ok` out-parameter returns **0** for text that is not a
number, and `std::max(-1, 0)` keeps the 0. In this reader 0 is not a sentinel — it is
track 0:

- `include/ModulationLayer.h:165` — `int triggerTrack = -1;` with the comment "the track
  (its persistent id) whose notes restart this modulator's cycle; -1 runs it free on the
  timeline". `-1` is "no track"; 0 is a track.
- `src/core/ModulationLayerPublisher.cpp:120-127` — `noteStarted(int trackId)` stamps
  every modulator whose published trigger track **equals** the track: a published 0
  restarts the modulator on every note of track 0.
- `src/core/ModulationLayerPublisher.cpp:66` — the constructor's own comment says why the
  arrays start at -1: "-1 for both, never the zero a bare atomic starts at: 0 is a time,
  and can be a track's id."

The writer (`src/core/ModulationLayer.cpp:81`) only emits the attribute when
`triggerTrack >= 0`, as an integer, so no saved project carries a non-numeric trigger:
the only way to reach the old line with junk is a hand-edited or damaged file — exactly
the block this reader is supposed to refuse. This was the one attribute of a
`<modulator>` with no checked reader; its siblings all have one:

| field | reader | rule |
|---|---|---|
| `phase` | merged into `readSourceFields` (`src/core/ModulationLayer.cpp:155`) | present and not a number → refuse (cluster 5182) |
| `unipolar`, `active`, `pervoice` | same helper | present and not `0`/`1` → refuse (new-p16-138) |
| route `channel`, `chain`, `effect`, `track` | `readRoute` (`:183-195`) via `intAttribute` | present and not a number → refuse (cluster 5184) |
| **`trigger`** | **now `readSourceFields` (`:155`); before: raw `toInt()` at `:175`** | **`bad` read as track 0** |

## The fix (this port)

`src/core/ModulationLayer.cpp`:

- `:175` (the raw `toInt()` in `readSource()`) is **gone**. `readSource()` now leaves
  `triggerTrack` at the documented `-1` default.
- `:155-164` — `readSourceFields()` checks phase, the three flags **and** the trigger
  track through the existing `intAttribute()` helper (`:142`), then keeps the
  "a negative parseable value still means no track" clamp:
  `source->triggerTrack = std::max(-1, source->triggerTrack);`
- `:240` — `loadModulator()` refuses the whole block when that helper returns false, in
  the same guard as before; an absent attribute keeps `-1`.
- `docs/MODULATION.md:170-172` states the rule next to the route-address and boolean rules.

Why the block and not "repair the attribute": that is the contract this reader already
applies to a phase, a boolean and a route address — "Nothing is guessed, so a truncated
block degrades to 'no modulation' rather than to something nobody authored"
(`docs/MODULATION.md:179-180`). Repairing only the trigger would leave one corrupt-input
rule different from its three siblings.

### Why the port's shape differs from the accepted fix

The accepted fix put the trigger read into the existing guard
(`if (!readSourcePhase(...) || !readSourceFlags(...) || !intAttribute(...))`). On this
line that literal shape fails two gates, both measured this session:

1. **complexity.** `loadModulator` is at CCN **10** on this line (measured with the gate's
   own tool: `python3 -m lizard src/core/ModulationLayer.cpp`, row
   `lmms::loadModulator@230-255`), and the gate fails on "an existing one whose CCN
   RISES" past the target of 10 (`tests/complexity-gate.sh:16-18`). One more `||` would
   make it 11.
2. **file length.** `src/core/ModulationLayer.cpp` was at exactly **500** code lines. The
   accepted fix's 7-line helper took it to 506 and the gate refused it — measured, not
   assumed: `gate-filelength.log`, `REGRESSION: new file over 500 lines:
   src/core/ModulationLayer.cpp (506)`, EXIT=1.

The port therefore merges the two thin helpers `readSourcePhase` and `readSourceFlags`
(the only caller of either was this one guard) into `readSourceFields`, whose trigger
check is one more line of the same guard. Measured result: `readSourceFields` CCN 6,
`loadModulator` CCN **9** (down from 10, so the ratchet cannot trip) and the file back
inside the ceiling — 499 code lines by the same tool
(`python3 -m lizard src/core/ModulationLayer.cpp`, summary row `499`), no longer listed as
over 500 in `gate-filelength-2.log`, EXIT=0. Behaviour is identical: same short-circuit
order (phase, flags, trigger), same refusal, same clamp.

## Callers and siblings checked

- `readSourceFields` has exactly one caller: `loadModulator` (`:240`). `readSourcePhase`
  and `readSourceFlags` were its only two callers before the merge — checked with
  `multi_grep` for all three names: the only hits outside `docs/` are
  `src/core/ModulationLayer.cpp:155` (definition), `:240` (the call), `:232`
  (loadModulator), `:602` (its only caller, `loadSettings`).
- The project path is `loadSettings` → `loadModulator`: control thread, not the audio
  path. `loadSettings` clears the layer first (`:591`), so a refused block leaves the
  layer empty rather than half-loaded.
- The command path does not parse text: `modulator.trigger_set`
  (`src/core/ControlCommandsModulatorTools.cpp:150-159`) resolves a real `Track` and
  stores `track->id()`; the per-voice path (`ControlCommandsModulatorVoices.cpp:97-133`)
  does the same and refuses `perVoice` without a track. No numeric string reaches
  `triggerTrack` there, so nothing there needed changing.
- The save path (`src/core/ModulationLayer.cpp:81`) is untouched: it still writes an
  integer, and only when `>= 0`. A saved `trigger="0"` — a real track-0 trigger — still
  loads as 0, which the new test asserts.
- The remaining raw read in `readSource()` is `rate` (`:171`); a non-numeric rate becomes
  0.0 and `validSource()` refuses it (`:413`, rate check at `:415`), so it cannot load — no
  equivalent defect.
- No header changed, so nothing beyond the targets built below needs rebuilding.

## Test matrix

| path | case | how it is covered |
|---|---|---|
| normal | a written trigger loads as its track (`"7"` → 7) | `aTriggerTrackLoadsAsWritten`, row "Follows" |
| normal | track 0 is a real trigger, not "missing" (`"0"` → 0) | same test, row "TrackZero" — guards a "treat 0 as none" fix |
| normal | absent attribute keeps `-1` | same test, row "Free" |
| failure | `trigger="bad"` refuses the modulator, layer stays empty | `aMalformedTriggerTrackIsRefused` row "word" |
| failure | `"3.5"` (starts like a number) and `"2147483648"` (overflows `int`) refuse | rows "fraction", "overflow" |
| reconfiguration | negative (`"-5"`) still clamps to `-1`, as before the fix | `aTriggerTrackLoadsAsWritten`, row "Negative"; reload path also covered by `ModulationLayerProjectRoundTripTest` |
| exhaustion | none added or changed: `MaxModulators`/`MaxRoutesPerModulator` untouched, and a refused block consumes no slot (`loadSettings` clears first) | family run below |
| audio thread | none: the change is in the project reader (control thread); no allocation, lock, log or wait added anywhere | `git diff` is the loader only |
| platform | `QString::toInt(int*, bool*)`, `std::max` only — no Qt-6-only API, builds on Qt 5.15/MSVC as the file already does | code review of the diff |

Determinism: both tests build a `QDomDocument` in memory and call `loadSettings()`; no
clock, sleep, thread, timer, file or ordering dependency.

## RED / GREEN (exit codes as printed by the tools this session)

**RED** — tests added, product code untouched:

```
cmake --build build --target ModulationLayerTest -j4           -> EXIT=0   (build-1-red.log)
cd build/tests && ctest -R '^ModulationLayerTest$' --output-on-failure
                                                                -> EXIT=8   (test-1-red.log)
FAIL!  : ModulationLayerTest::aMalformedTriggerTrackIsRefused(word)     Actual 1 / Expected false
FAIL!  : ModulationLayerTest::aMalformedTriggerTrackIsRefused(fraction) Actual 1 / Expected false
FAIL!  : ModulationLayerTest::aMalformedTriggerTrackIsRefused(overflow) Actual 1 / Expected false
   Loc: [../../tests/src/core/ModulationLayerTest.cpp(736)]
PASS   : ModulationLayerTest::aTriggerTrackLoadsAsWritten()
```

**GREEN** — fix applied:

```
cmake --build build --target ModulationLayerTest zene -j4       -> EXIT=0   (build-6-final.log)
cd build/tests && ctest -R '^ModulationLayerTest$' --output-on-failure
                                                                -> EXIT=0   (test-6-green.log)
```

**Family** — every test that loads or drives the modulation layer, rebuilt (the core is
an object library, so a stale binary would hide the fix) and run:

```
cmake --build build -j4 --target ModulationLayerValueTest ModulationAudioViewTest
    ControlModulatorCommandsTest ModulationLayerProjectRoundTripTest ProjectOpenIntegrityTest
    InstrumentLayersCommandsTest ModulatorToolsTest ModulatorPanelTest
                                                                -> EXIT=0   (build-3-family.log)
ctest -R '^(those nine)$'                                       -> EXIT=0   (test-9-family-final.log)
9/9 Passed: ModulationLayerValueTest, ModulationLayerTest, ModulationAudioViewTest,
ControlModulatorCommandsTest, ModulationLayerProjectRoundTripTest, ProjectOpenIntegrityTest,
InstrumentLayersCommandsTest, ModulatorToolsTest, ModulatorPanelTest
```

`InstrumentLayersCommandsTest` (round-trips `modulator.trigger_set` through save and undo)
and `ProjectOpenIntegrityTest` (the fixture `.mmp`) are the collateral-damage checks: valid
triggers still load and old projects are unchanged.

## Step 4b — the test proves it catches the bug (final fix)

```
git diff -- src/core/ModulationLayer.cpp > logs/fix.patch       -> DIFF_EXIT=0    (79 lines)
git apply -R logs/fix.patch                                     -> REVERT_EXIT=0
cmake --build build --target ModulationLayerTest -j4            -> EXIT=0          (build-7-reverted.log)
cd build/tests && ctest -R '^ModulationLayerTest$' --output-on-failure
                                                                -> EXIT=8          (test-7-reverted.log)
   FAIL! : ModulationLayerTest::aMalformedTriggerTrackIsRefused(word) Actual 1 / Expected false
git apply logs/fix.patch                                        -> REAPPLY_EXIT=0
cmake --build build --target ModulationLayerTest zene -j4       -> EXIT=0          (build-8-reapplied.log)
cd build/tests && ctest -R '^ModulationLayerTest$' --output-on-failure
                                                                -> EXIT=0          (test-8-reapplied.log)
```

An earlier round of the same proof (before the helper merge, `build-4-reverted.log`,
`test-4-reverted.log` EXIT=8, `build-5-reapplied.log`, `test-5-reapplied.log` EXIT=0) gave
the same verdicts; the numbers above are the final code.

## Gates

`python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
(`feature-check.log`), unpiped:

```
feature-check kads-5183-port (base 8e48d6bd3, 3 changed files; ...)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
FEATURECHECK_EXIT=0
```

The gate's own logs are in `logs/feature-check/` (fork-sources, all-sources-reproduce,
no-upstream-regression, check-namespace, no-tautology, doc-figures). The intermediate
file-length measurement that forced the helper merge is `gate-filelength.log` (EXIT=1,
"new file over 500 lines: src/core/ModulationLayer.cpp (506)"); after the merge,
`gate-filelength-2.log` (EXIT=0). No gate, limit or baseline was edited.

Registration: no file was added. `src/core/ModulationLayer.cpp` is a fork-NEW source and
`tests/src/core/ModulationLayerTest.cpp` is registered in `tests/all-sources.txt`; the
fork-sources and all-sources-reproduce gates both pass, which is the registration check.
`docs/MODULATION.md` is prose; doc-figures passes with it.

## Realtime, undo, commands

- No audio-path function changed: the loader runs on the control thread
  (`loadSettings` → `loadModulator`), and the audio thread only reads the published
  atomics (`m_triggerTrack`, `m_triggeredAt`) that this change never touches. No
  allocation, lock, log or wait is added.
- Undo: no command, no journal write, no undo step. A refused block is a load error, the
  same as the phase/boolean/route-address refusals. `tools/mcp-zene-control/
  zene_control/commands_snapshot.json` is unchanged — no `ControlCommands*` file is in the
  diff.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.**
  Reverted: `EXIT=8`, `FAIL! : ...aMalformedTriggerTrackIsRefused(word) Actual 1 / Expected
  false` (`test-7-reverted.log`). Restored: `EXIT=0` (`test-8-reapplied.log`). The patch
  round trip itself: `REVERT_EXIT=0`, `REAPPLY_EXIT=0`.
- **The test is deterministic.** In-memory `QDomDocument`, no clock, sleep, thread, file or
  ordering dependency; the injected texts are `bad`, `3.5`, `2147483648`, `7`, `0`, `-5`
  and absent.
- **The fix is at the cause and complete.** The single unchecked conversion is replaced by
  the checked `intAttribute()` in `readSourceFields` (`src/core/ModulationLayer.cpp:155`),
  which refuses the block; `loadModulator`'s guard is `:240`; the clamp for parseable
  negatives is preserved. Callers: `readSourceFields` ← `loadModulator` ← `loadSettings`
  only. Siblings: phase, the three flags, route address/track and `rate` were each checked
  and stay consistent (table above).
- **No collateral damage.** Valid triggers load unchanged (`7` → 7, `0` → 0, absent → -1,
  `-5` → -1, all asserted); a present non-numeric trigger refuses its block exactly as a
  malformed phase, boolean or route address already does, and only that block. The writer
  is untouched, so every file this tree writes loads as before — the nine family tests
  pass (`test-9-family-final.log`). No limit was added or changed. The one structural
  change (`readSourcePhase` + `readSourceFlags` → `readSourceFields`) is behaviour-neutral
  and was made because both ratchets would otherwise fail on this line, measured above.
- **Gate status:** all eight rows PASS, `FEATURECHECK_EXIT=0` (`feature-check-2.log`, the
  run that includes this report).
- **Pre-submit check:** `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> 5183-port`
  -> `RESULT: PASS - submit`, `SUBMIT_CHECK_EXIT=0` (`submit-check-3.log`, the run on the
  final tree; `submit-check.log` and `submit-check-2.log` gave the same result). Its five ASK
  items are the five bullets above: the red/green exit codes, the deterministic in-memory
  seam and its injected values, the caller/sibling check, the collateral-damage cases, and
  the ALREADY-FIXED/FALSE-POSITIVE evidence (not applicable: the verdict is FIXED, and the
  defect is shown at `8e48d6bd35:src/core/ModulationLayer.cpp:175`).
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable — the verdict is FIXED, and
  the defect is shown at `8e48d6bd35:src/core/ModulationLayer.cpp:175` with the RED run
  proving the reader accepted the corrupt block (`loadSettings` returned 1).

## Other findings (not fixed here)

1. `readSource()` still reads `rate` with a raw `toDouble()` (`src/core/ModulationLayer.cpp:171`);
   `validSource()` refuses the resulting 0, so it is not a defect today, but it is the last
   raw numeric read in this reader.
2. This file sits on the 500-code-line ceiling (499 by lizard's count): any further fix
   here must remove a line to add one. Worth a compression pass in its own unit, not in
   this one.
