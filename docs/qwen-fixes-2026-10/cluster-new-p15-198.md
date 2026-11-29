FIXED

# Cluster new-p15-198: Lua note positions and lengths can overflow the signed tick range

`new-p15-198: FIXED`

## The decision (REAL)

The finding points at `src/core/ScriptBindings.cpp:825` (historical). The function is
`LuaPatternClip::addPannedNote()`, `src/core/ScriptBindings.cpp:834-845` before this change
(clamps at `:840-841`). Its two
timing clamps were one-sided:

```cpp
	command.i1 = std::max(0, pos);
	command.i2 = std::max(1, length);
```

There is no upper bound on either value, and nothing looks at their **sum**. That sum is the note's
end: `Note::endPos()` (`include/Note.h:344-348`) is `pos() + l`, whose operands are `tick_t`
(`include/LmmsTypes.h:35`: `using tick_t = std::int32_t`) — a signed 32-bit add. `addNoteAt(60,
INT_MAX, 1, 100)` therefore stores position `2147483647` with length `1`, and every reader of the
note's end computes `2147483648`: signed overflow, undefined behaviour, and on this build
`INT_MIN` — a note that ends before it starts.

* The producer is the only one: `ScriptCommand::Type::AddNote` is created in exactly one place,
  this function (`src/core/ScriptBindings.cpp:845` after the fix), and applied by
  `applyAddNote()` (`src/core/ScriptEngine.cpp:481-493`), which stores the two values unchanged.
* Every Lua entry point funnels here: `addNote` (`:830-833`), `addNoteAt`
  (`include/ScriptBindings.h:263`), `addNote` on a `LuaNote` (`:830`), and
  `LuaNoteBuilder::addTo` (`include/ScriptBindings.h:278-281`).
* The end is consumed on the reachable paths: `MidiClip::updateLength()`
  (`src/tracks/MidiClip.cpp:147`, `std::max<tick_t>(max_length, note->endPos())`), playback
  (`src/tracks/InstrumentTrack.cpp:1110`, `:1138`, `:1143`, where `endPos()` becomes a frame
  count), and the note editor (`src/gui/noteeditor/NoteCanvas.cpp:220`).

The RED run reproduces the finding exactly (`logs/test-1-red.log`, `EXIT=8`):

```
FAIL!  : ScriptBindingsTest::patternClipNoteExtentStaysWithinTheTickRange() 'extentFits(*top)' returned FALSE.
         (pos 2147483647 + length 1 = 2147483648, tick range 0..2147483647)
   Loc: [../../tests/src/core/ScriptBindingsTest.cpp(884)]
Totals: 32 passed, 1 failed, 0 skipped, 0 blacklisted, 584ms
```

## The fix (at the cause)

`src/core/ScriptBindings.cpp:835-853` — the position and the length are now bounded **together**,
in the producer that owns both:

```cpp
	constexpr tick_t MaxTick = std::numeric_limits<tick_t>::max();
	...
	command.i1 = std::clamp(pos, 0, static_cast<int>(MaxTick - 1));
	command.i2 = std::clamp(length, 1, static_cast<int>(MaxTick - command.i1));
```

The position the script asked for is kept; the length gives way, so `pos + length <= INT_MAX` holds
by construction and `Note::endPos()` is a defined value for every note the Lua surface creates.
`#include <limits>` was added for the constant. Nothing else changed: same command type, same
fields, same thread, same queue.

**Why not `MaxSongLength`.** The sibling control-surface command `note.add` validates `position`
to `0..MaxSongLength` and `length` to `1..MaxSongLength` (`src/core/ControlCommandsNotes.cpp:72-82`, the bounds at `:77-78`;
`include/Song.h:81`: `MaxSongLength = 9999 * DefaultTicksPerBar` = 1,919,808). Adopting that bound
would have been a behaviour change of its own: a Lua script can add a note at tick 3,000,000 today
with a small length, no overflow anywhere, and clamping it would break a working project. The
tick-range invariant is the only bound this defect needs, and it changes nothing that already
fitted. The sibling command cannot overflow at all — its schema caps both operands at
`MaxSongLength`, so the two sum to at most 3,839,616 ticks, 0.18 % of the range.

**Realtime / undo / commands.** The change is in the script-side producer (worker thread), not on
any audio path; `std::clamp` and a `constexpr` are arithmetic, so nothing added allocates, locks,
waits, does I/O or logs, and the `ScriptCommand` still travels in the pre-allocated queue. No
journal call was added or moved, so `addCheckPoint()` and undo behaviour are untouched (one
`AddNote` command, as before). No control command, schema, reversibility class or snapshot entry
changed: `tools/mcp-zene-control/zene_control/commands_snapshot.json` is not in the diff.

## Test matrix

The regression is `ScriptBindingsTest::patternClipNoteExtentStaysWithinTheTickRange`
(`tests/src/core/ScriptBindingsTest.cpp:866-914`), a slot in the existing test file for the area.

| Path | Case | Assertion |
|---|---|---|
| failure (the finding) | `addNoteAt(60, INT_MAX, 1, 100)` | stored `pos + length <= INT_MAX`, `pos >= 0`, `length >= 1` |
| failure, two large positives | `addNoteAt(60, 1000, INT_MAX, 100)` | sum `<= INT_MAX`; position stays `1000`, length becomes `INT_MAX - 1000` |
| exhaustion | `addNoteAt(60, INT_MAX, INT_MAX, 100)` | sum `<= INT_MAX`, `length >= 1` |
| normal path | `addNoteAt(60, 96, 48, 100)` | `pos == 96`, `length == 48` — unchanged |
| lower bound (regression of the old clamp) | `addNoteAt(60, -7, 0, 100)` | `pos == 0`, `length == 1` — unchanged |
| reconfiguration / null target | `LuaPatternClip{}.addNoteAt(60, INT_MAX, 1, 100)` | no command queued (pending count 0), no crash |
| audio thread | not applicable: the producer runs on the script worker, the queue is fixed-capacity, no allocation added |
| platform | `std::clamp` / `std::numeric_limits` only; no Qt-6-only API, nothing POSIX-specific in the test |

The assertions read the **stored** `Note` (reached with `ScriptEngine::patternClipAt`, the same
accessor the binding uses), not just the wrapper, and compute the end in 64 bits — so an
out-of-range pair is visible instead of itself being undefined.

## Commands and exit codes (all logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-198.r1/logs`)

| # | Exact command (from the worktree unless stated) | Exit | Log | What it showed |
|---|---|---|---|---|
| 1 | `cmake --build build --target ScriptBindingsTest -j4` | 0 | `build-1-red.log` | test file compiles |
| 2 | `cd build/tests && ctest -R ScriptBindingsTest --output-on-failure` | **8** | `test-1-red.log` | RED: `pos 2147483647 + length 1 = 2147483648` |
| 3 | `cmake --build build --target ScriptBindingsTest -j4` | 0 | `build-2-green.log` | product file + test relinked |
| 4 | `cd build/tests && ctest -R ScriptBindingsTest --output-on-failure` | **0** | `test-2-green.log` | GREEN: `1/1 Test #315: ScriptBindingsTest ... Passed` (the suite reports 32 passed + this slot failing in the RED run) |
| 5 | `cmake --build build --target ScriptEngineTest ScriptStabilisationTest -j4` | 0 | `build-3-family.log` | family rebuilt against the changed core |
| 6 | `cd build/tests && ctest -R "^(ScriptBindingsTest\|ScriptEngineTest\|ScriptStabilisationTest)$" --output-on-failure` | 8 | `test-3-family.log` | ScriptBindingsTest + ScriptStabilisationTest pass; ScriptEngineTest fails at `ScriptEngineTest.cpp(645)` — `tripleoscillator` is not built in this worktree (pre-existing, see below) |
| 7 | `git diff -- src/core/ScriptBindings.cpp > <logs>/fix.patch` | 0 | `4b-1-diff.log` | 33-line patch, product file only |
| 8 | `git apply -R <logs>/fix.patch` | 0 | `4b-2-revert.log` | fix removed, test kept (`git diff --stat`: test file only) |
| 9 | `cmake --build build --target ScriptBindingsTest ScriptEngineTest -j4` | 0 | `build-4b-red.log` | recompiled |
| 10 | `cd build/tests && ctest -R "^(ScriptBindingsTest\|ScriptEngineTest)$" --output-on-failure` | **8** | `test-4b-red.log` | ScriptBindingsTest FAILs again: same assertion, same numbers (line 884) |
| 11 | `git apply <logs>/fix.patch` | 0 | `4b-3-apply.log` | fix restored (`git diff --stat`: both files) |
| 12 | `cmake --build build --target ScriptBindingsTest ScriptEngineTest -j4` | 0 | `build-4b-green.log` | recompiled |
| 13 | `cd build/tests && ctest -R "^(ScriptBindingsTest\|ScriptEngineTest)$" --output-on-failure` | 8 | `test-4b-green.log` | ScriptBindingsTest passes; the only failure is `ScriptEngineTest.cpp(645)` |
| 14 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `gates-1.log` | `RESULT: PASS`, 8 PASS rows |

`ScriptEngineTest::testInstrumentParameterReadWrite` fails identically **with and without** the fix
(runs 10 and 13, same line, `Actual "dummy"` / `Expected "TripleOscillator"`): this build tree has
no `tripleoscillator` plugin binary (`build/plugins/TripleOscillator/` holds only generated CMake
files), so the plugin cannot be loaded. It is not caused by this change and is listed under Other
findings; the family result that matters here is the `ScriptBindingsTest` line, exit 0 in runs 4
and 13.

## Siblings and callers checked

* `LuaPatternClip::addNote` (`src/core/ScriptBindings.cpp:829-832`), `addNoteAt`
  (`include/ScriptBindings.h:263`), `LuaNoteBuilder::addTo` (`include/ScriptBindings.h:278-281`) —
  all call `addPannedNote`, so all get the paired bound.
* The other producer of note data, `ScriptCommand::Type::AddNote`, does not exist; `applyAddNote`
  (`src/core/ScriptEngine.cpp:481-493`) has one caller, the switch at `:530-531`.
* The same command family on the control surface, `note.add` (`src/core/ControlCommandsNotes.cpp:92-167`),
  is bounded by its schema (`:72-82`) and never overflows, as shown above; `note.move` /
  `note.resize` produce different commands and were not touched.
* `LuaPatternClip::setLengthTicks` (`src/core/ScriptBindings.cpp:801-808`) is a sibling on the clock
  but a different command (`SetClipLength` → `Clip::changeLength`), which stores the value without
  adding anything to it; the finding is about note extents and this fix does not change it.
* Wider types: `tick_t` is 32-bit throughout (`include/LmmsTypes.h:35`), and the value flows
  unchanged into `Note`'s `TimePos m_pos` / `m_length`. Nothing widens or narrows on the way, so
  the producer is the only place the pair can be validated.

## Self-check

**1. Does the regression test FAIL with the product change reverted and PASS with it? (exit codes)**

Yes, twice. RED without the fix: `git apply -R <logs>/fix.patch` (EXIT 0, `4b-2-revert.log`),
`cmake --build build --target ScriptBindingsTest ScriptEngineTest -j4` (EXIT 0, `build-4b-red.log`),
`ctest -R "^(ScriptBindingsTest|ScriptEngineTest)$" --output-on-failure` (EXIT **8**,
`test-4b-red.log`) with
`FAIL! : ScriptBindingsTest::patternClipNoteExtentStaysWithinTheTickRange() ... (pos 2147483647 + length 1 = 2147483648 ...)`.
GREEN restored: `git apply <logs>/fix.patch` (EXIT 0, `4b-3-apply.log`), rebuild (EXIT 0,
`build-4b-green.log`), `ctest -R ScriptBindingsTest` (EXIT **0**, `test-2-green.log`). The very first
RED before the product file was touched is `test-1-red.log` (EXIT 8).

**2. Is the test deterministic — which seam or injected values does it use?**

Yes. It injects the numbers: `MaxTick` and `MaxTick - 1000` are computed from
`std::numeric_limits<tick_t>`, the positions and lengths are literals, and the only seam is the
public wrapper call (`LuaPatternClip::addNoteAt` → `ScriptEngine::processCommands()`), the same
synchronous apply the other slots in this file use. No clock, sleep, timer, thread, file or
ordering between threads is involved.

**3. Is the fix at the cause and complete — every caller and sibling checked?**

Yes; see "Siblings and callers checked". The cause is the producer clamping two independent values
while the consumer adds them, so the producer now validates the pair. The single apply path, the
three Lua entry points and the control-surface sibling are all accounted for; the tick type is
32-bit end to end, so no wider type re-introduces the overflow after the check.

**4. Any collateral damage — old projects, saved data, other callers?**

* No load path changed: `Note::loadSettings`, `MidiClip::loadSettings` and the file format are
  untouched, so every saved project loads exactly as before, including one written by an older
  build.
* Only a pair whose sum exceeds `INT_MAX` is altered; the third and fourth rows of the test matrix
  pin that an ordinary note (96/48) and the historical lower clamp (−7/0 → 0/1) behave exactly as
  before.
* The other producer (`note.add`) already refuses those values by schema, and no other caller of
  `addPannedNote` passes an unbounded value; a script that adds notes inside the range sees no
  change.
* No control command, snapshot, undo journal call or audio-path code was touched — `feature_check.py`
  reports 8 PASS rows including `fork-sources`, `all-sources-reproduce`, `no-upstream-regression`,
  `complexity` and `file-length` (`gates-1.log`, EXIT 0).

**5. ALREADY-FIXED / FALSE-POSITIVE evidence?**

Not applicable — the verdict is FIXED, and the pre-fix hunk (`std::max(0, pos)`,
`std::max(1, length)`) plus the RED run above are the proof that the defect was live on this branch.

## Other findings

* `ScriptEngineTest::testInstrumentParameterReadWrite` fails in this worktree because
  `tripleoscillator` has no built plugin binary under `build/plugins/` (the test expects
  `displayName() == "TripleOscillator"` and gets `"dummy"`). It fails identically with the fix
  reverted (runs 10 and 13 above), so it is an environment gap, not a regression. Not fixed here.
* `MidiClip::updateLength()` (`src/tracks/MidiClip.cpp:150`) calls
  `TimePos(max_length).nextFullBar()`, which adds `ticksPerBar() - 1` to the note's end; with an end
  at the very top of the tick range that add overflows. It is not reachable from the Lua surface
  (a PatternStore clip takes the `beatClipLength()` branch at `:135-140`, and that branch only reads
  `pos + 1` of *step* notes), and it is pre-existing for any note that reaches the range top from a
  project file or from a pattern clip mirrored onto a song clip (`ClipLinks::mirrorContent`). Left
  alone: outside this finding, and a fix there would change how loaded projects are resized.
* `LuaPatternClip::setLengthTicks` (`src/core/ScriptBindings.cpp:801-808`) still clamps only the
  lower bound, so a clip can be asked for `INT_MAX` ticks. `Clip::changeLength` stores it without
  adding to it, so it does not overflow; flagged for a separate look, not fixed here.
