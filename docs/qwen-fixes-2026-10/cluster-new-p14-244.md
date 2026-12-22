ALREADY-FIXED

# cluster new-p14-244: default capture edge wrong for negative ticks

## Verdict
REAL as reported, but already fixed on this branch by commit `fb3a380819`
("Fix retro MIDI negative capture edge (new-p16-189)"), an ancestor of HEAD
(`be86a89e2f23dfaeef6f3a974ab828d89844673f`; `git merge-base --is-ancestor
fb3a380819 HEAD` exit 0). No product or test code changed in this pass; the
tree was byte-identical to HEAD after the RED/GREEN proof cycle.

## Evidence: the fixed code
- `include/RetroMidiClipWriter.h:96` — omission is `std::optional<tick_t>`
  defaulting to `std::nullopt`, not a tick sentinel:
  `std::optional<tick_t> windowEndTick = std::nullopt`.
- `src/core/RetroMidiClipWriter.cpp:141-142` — the fallback is the start tick
  only when omitted, and `windowEndOf` then takes the latest note event:
  `std::max(windowStartTick, windowEndTick.value_or(windowStartTick))`.
- Contract documenting it: `include/RetroMidiClipWriter.h:69-71` ("If omitted,
  the latest note event supplies the edge").
- Regression already present:
  `tests/src/core/RetroMidiCaptureCommandsTest.cpp:312-332`
  (`omittedWindowEndAtNegativeTickUsesLatestEvent`): unmatched note-on at tick
  `-10`, start `-10`, edge omitted -> `windowEnd == -10`, length 1.
- Callers checked for consistency: `src/core/ControlCommandsMidi.cpp:465-466`
  and `src/core/ControlCommandsSessionCapture.cpp:93-94` both pass an explicit
  capture end; the omitted-edge default is exercised only by writer tests.
  A `-1` tick is now a real edge when supplied explicitly and can no longer be
  mistaken for omission.

## Commands and exits (this session; logs in the run log folder)
| Step | Command | EXIT | Log |
|---|---|---:|---|
| Build test target (HEAD) | `cmake --build build --target RetroMidiCaptureCommandsTest -j4 > .../build-1.log 2>&1` | 0 | build-1.log |
| CTest registration (from `build/tests`) | `ctest -N -R '^RetroMidiCaptureCommandsTest$' > .../test-2.log 2>&1` | 0 | test-2.log (Test #191) |
| GREEN on HEAD | `ctest -R '^RetroMidiCaptureCommandsTest$' --output-on-failure > .../test-3-green-head.log 2>&1` | 0 | test-3-green-head.log (1/1 passed) |
| Extract fix patch | `git diff fb3a380819^ fb3a380819 -- include/RetroMidiClipWriter.h src/core/RetroMidiClipWriter.cpp > .../fix.patch` | 0 | fix.patch |
| Reverse product fix | `git apply -R .../fix.patch` | 0 | — |
| Build reverted | `cmake --build build --target zene RetroMidiCaptureCommandsTest -j4 > .../build-2-red.log 2>&1` | 0 | build-2-red.log |
| RED run | `ctest -R '^RetroMidiCaptureCommandsTest$' --output-on-failure > .../test-4-red.log 2>&1` | 8 | test-4-red.log: `Actual (written.windowEnd): -1`, `Expected (-10): -10` at `RetroMidiCaptureCommandsTest.cpp(327)`; 19 passed, 1 failed |
| Restore product fix | `git apply .../fix.patch` | 0 | — |
| Build restored | `cmake --build build --target zene RetroMidiCaptureCommandsTest -j4 > .../build-3-green.log 2>&1` | 0 | build-3-green.log |
| GREEN restored | `ctest -R '^RetroMidiCaptureCommandsTest$' --output-on-failure > .../test-5-green.log 2>&1` | 0 | test-5-green.log (1/1 passed) |
| Build family siblings | `cmake --build build --target MidiRetroCaptureTest RetroMidiRingTest -j4 > .../build-5-family.log 2>&1` | 0 | build-5-family.log |
| Family run | `ctest -R 'RetroMidi\|MidiRetro' --output-on-failure > .../test-8-family.log 2>&1` | 0 | test-8-family.log (3/3 passed: MidiRetroCaptureTest, RetroMidiCaptureCommandsTest, RetroMidiRingTest) |
| Feature gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../gate-1.log 2>&1` | 0 | gate-1.log (RESULT: PASS, all 8 gates) |

Fresh re-verification on unmodified HEAD (`164a941aeb`) repeated the cycle:
`cmake --build build --target zene RetroMidiCaptureCommandsTest -j4 > .../build-6-verify.log 2>&1`
(exit 0), GREEN `ctest -R '^RetroMidiCaptureCommandsTest$' --output-on-failure`
from `build/tests > .../test-9-verify-green.log` (exit 0), `git apply -R .../fix.patch`
(exit 0), rebuild `> .../build-7-red.log` (exit 0), RED ctest
`> .../test-10-red.log` (exit **8**: `Actual (written.windowEnd): -1`,
`Expected (-10): -10` at `RetroMidiCaptureCommandsTest.cpp(327)`),
`git apply .../fix.patch` (exit 0), rebuild `> .../build-8-green.log` (exit 0),
GREEN ctest `> .../test-11-green.log` (exit 0), family
`ctest -R 'RetroMidi\|MidiRetro' > .../test-12-family.log` (exit 0, 3/3), and
`feature_check.py > .../gate-4.log` (exit 0, RESULT: PASS). `git status` was
clean after restoring the patch (no product diff on HEAD).

An earlier family attempt (`test-6-family.log`, `test-7-family.log`) failed only
because `MidiRetroCaptureTest`/`RetroMidiRingTest` binaries had not been built
in this worktree ("Unable to find executable", exit 8); after building them
(`build-5-family.log`, exit 0) the family passed 3/3.

## Test matrix
- Normal omitted-edge path (negative): covered by
  `omittedWindowEndAtNegativeTickUsesLatestEvent` — RED exit 8 without the fix,
  GREEN exit 0 with it. Deterministic: tick `-10` injected directly, no clock,
  sleep, thread or race.
- Explicit-edge / later-event path: existing writer tests in the same binary
  (e.g. `unmatchedNoteOnIsClosedAtTheWindowEnd`, `heldNoteClosesAtCaptureEdge`)
  pass; both production callers pass explicit ends and rebuilt cleanly.
- Refusal/exhaustion/reconfiguration: `emptyWindowWritesNothing` (null clip,
  null events, empty window) still passes; the writer holds no ring state.
- Audio-thread constraints: untouched — `std::optional` is stack value handling
  on the GUI/control consumer path documented in the header.
- Compatibility: no serialization, save/load or schema change; explicit edges
  keep the prior `max(start, edge)` clamp.

## Files committed
- `docs/qwen-fixes-2026-10/cluster-new-p14-244.md` (this report)
- `tests/fork-sources.txt` (registration for the new report)

No product or test source changed in this pass — the fix landed in
`fb3a380819` (cluster new-p16-189).

## Self-check
1. **Regression fails without the product change, passes with it.** The test is
   `RetroMidiCaptureCommandsTest::omittedWindowEndAtNegativeTickUsesLatestEvent`
   (already in-tree). With the product hunks of `fb3a380819` reverse-applied
   (`git apply -R fix.patch`, exit 0) and rebuilt (exit 0), `ctest -R
   '^RetroMidiCaptureCommandsTest$'` exited **8** (`test-4-red.log`, and again
   `test-10-red.log` in the fresh re-verification):
   `Actual (written.windowEnd): -1`, `Expected (-10): -10`). With the patch
   restored and rebuilt (exit 0), the same command exited **0**
   (`test-5-green.log`, `test-11-green.log`); on unmodified HEAD it also exited 0
   (`test-3-green-head.log`).
2. **Deterministic.** The test injects `RetroMidiEvent::tick = -10` directly,
   passes start `-10` and omits the end argument. No wall clock, sleep, thread
   or race is involved.
3. **Cause and completeness.** The omission representation lives only in
   `writeWindowToClip`'s signature (`include/RetroMidiClipWriter.h:96`) and its
   one fallback site (`src/core/RetroMidiClipWriter.cpp:141-142`); there is no
   sibling writer or overload. Both production callers
   (`src/core/ControlCommandsMidi.cpp:465-466`,
   `src/core/ControlCommandsSessionCapture.cpp:93-94`) pass explicit capture
   ends and rebuilt cleanly in the `zene` target; explicit edges keep the prior
   `max(start, edge)` clamp, so `-1` supplied explicitly remains a real edge.
4. **No collateral damage.** No product, serialization, save/load or schema
   change in this pass (docs + registration only); no limit or check added.
   The `zene` binary and the full `RetroMidi|MidiRetro` family (3/3) pass.
5. **ALREADY-FIXED evidence.** Verdict rests on
   `include/RetroMidiClipWriter.h:96` (`std::optional<tick_t>` default
   `std::nullopt`), `src/core/RetroMidiClipWriter.cpp:141-142` (omitted edge
   falls back to the start tick, then the latest note event wins via
   `windowEndOf`), the contract at `include/RetroMidiClipWriter.h:69-71`, and
   ancestor commit `fb3a380819` (`git merge-base --is-ancestor` exit 0). The
   RED/GREEN cycle above proves the in-tree regression catches the original
   defect rather than passing vacuously.

## Other findings
None.
