FALSE-POSITIVE

# Cluster gui-1202-session-a-lua-script-can-require-a-sibli-4a2f1a27cf19

Finding `src/core/ScriptEngine.cpp:527` — *"The fixture adds its track to the Pattern Editor, not the
Arranger"*. Control `b-lua-require-sibling-module` (*A Lua script can require a sibling module file in its
own folder*, `docs/050-features/Q050-051.md`), GUI sweep `050/m0-train-60`. The sweep ran
`{FIXTURES}/lua/main.lua` and `require-outside.lua` through File > Run Script..., watched the **Arranger's**
track list, and recorded "main.lua reported Script finished, but util says 42 did not appear in the
arranger". It also records "Luna doubted it ... but the owner's expected use says otherwise".

## Verdict

Not a product defect. The sweep's own fixture asks for a **Pattern Editor** row:
`zene.song():patternStore():addInstrumentTrack()`. That binding creates the row in `Engine::patternStore()`
by name, by the command's own declaration and by the `PatternStore` class contract, and the row appears
there. This session's run of the sweep's own files (`m0-train-60/fixtures/lua`, unchanged since
`m0-train-58`) shows it:

- `script.run` on `main.lua`: `ok: true`, `changed_project: true`, log `["hello from util.lua, answer 42"]`.
- the PatternStore probe went `(1, ['Kicker'])` → `(2, ['Kicker', 'util says 42'])`.
- `track.list` (the Arranger) was `['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']`
  before **and** after — the container the sweep watched, which this fixture never writes.
- the screenshot (product's `window.screenshot`, `logs/capture-2/pattern-editor.png`, sha256
  `34c511723cc67ea31f2ee9a6f895973a1a1b071dd7ebb03c03095acfb5a01fa0`) shows the Arranger with those four
  tracks and the Pattern Editor panel holding the rows `Kicker` and `util says 42`.

The second half of the control holds too: `require-outside.lua` is refused with
`require '../outside': '..' is not allowed in a module name` and neither container gained anything.

The owner's expected outcome — an Arranger row named `util says 42` — is reachable from a Lua script
through the command the arrangement uses: `zene.command('track.add', {type = 'instrument', name = 'util says
42'})` grew the Arranger to `[..., 'util says 42']` in the same run. Nothing is missing from the product,
and the fixture never asks the Song for a track. Making `patternStore():addInstrumentTrack()` write into the
Song would change the documented script API and break the test that pins it
(`tests/src/core/ScriptBindingsTest.cpp:322-334`, passed this session).

## Code evidence (file:line, read this session)

- Fixture, outside the repository:
  `/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-60/fixtures/lua/main.lua` is
  `local util = require("util")`, `local t = zene.song():patternStore():addInstrumentTrack()`,
  `t:setName("util says " .. util.answer)`. It asks the PatternStore, never the Song.
- `src/core/ScriptEngine.cpp:526-528` — the apply side:
  `case ScriptCommand::Type::AddInstrumentTrack: Track::create(Track::Type::Instrument, Engine::patternStore());`
- `include/ScriptEngine.h:162` — the command's own declaration:
  `AddInstrumentTrack, //!< create an instrument row in the pattern store`.
- `src/core/ScriptBindings.cpp:920-927` — `LuaPatternStore::addInstrumentTrack()` enqueues that command,
  flushes it, and reads the new row back with `engine->trackAt(engine->patternTrackCount() - 1)`.
- `src/core/ScriptEngine.cpp:850-858` — `patternTrackCount()` and `trackAt()` index
  `Engine::patternStore()->tracks()`: the readback is the same container.
- `include/PatternStore.h:60-62` — the class contract: *"Do not confuse tracks and clips in the PatternStore
  with PatternTracks and PatternClips. - PatternTracks are used in the Song Editor."*
  (`class LMMS_EXPORT PatternStore : public TrackContainer` at `:64`.)
- `src/gui/MainWindow.cpp:381-382` — File > *Run &Script...* is bound to `MainWindow::runScript`;
  `:1096-1112` — it only picks a path and invokes `script.run` with `{"path": path}`, the command this
  session's driver used. The menu makes no claim about which view shows the result.
- `tests/src/core/ScriptBindingsTest.cpp:322-334` — `instrumentTrackWrapper` pins the contract:
  `store.addInstrumentTrack()` then `engine->trackAt(0)` is the new PatternStore row. Passed this session.
- `src/core/ControlTrackCreation.cpp:59-64` — `updatePatternEditor()` refreshes the Pattern Editor only when
  the container is `Engine::patternStore()`: the control plane itself treats the two containers as two panels.

## Commands and exits (copied from this session's logs in the run's `logs/` folder)

| # | command | EXIT | log |
|---|---------|------|-----|
| 1 | `cmake --build build --target ScriptBindingsTest -j4 > logs/build-1.log 2>&1` | 0 | `build-1.log` |
| 2 | `cd build/tests && ctest -R ScriptBindingsTest --output-on-failure > logs/test-1.log 2>&1` (1/1 Passed) | 0 | `test-1.log` |
| 3 | `PYTHONPATH=$PWD/tests QT_QPA_PLATFORM=offscreen python3 logs/repro-1.py $PWD/build/zene <m0-train-60>/fixtures/lua logs > logs/repro-1.log 2>&1` | 0 | `repro-1.log` |
| 4 | `PYTHONPATH=$PWD/tests QT_QPA_PLATFORM=offscreen python3 logs/repro-2-negative.py $PWD/build/zene <m0-train-60>/fixtures/lua > logs/repro-2.log 2>&1` | 1 | `repro-2.log` |
| 5 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-1.log 2>&1` | 0 | `gate-1.log` |
| 6 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-2.log 2>&1` | 0 | `gate-2.log` |
| 7 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> <unit> > logs/submit-1.log 2>&1` | 0 (`RESULT: PASS - submit`) | `submit-1.log` |

`<worktree>` = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1202-session-a-lua-script-can-require-a-sibli-4a2f1a27cf19`;
every command ran with that directory as the working directory (command 2 from `build/tests`).
`<m0-train-60>` = `/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-60`.

### Re-run in the same run folder (logs numbered 2-3), so the evidence is current

| # | command | EXIT | log |
|---|---------|------|-----|
| 8 | `cmake --build build --target ScriptBindingsTest -j4 > logs/build-2.log 2>&1` | 0 | `build-2.log` |
| 9 | `cd build/tests && ctest -R ScriptBindingsTest --output-on-failure > logs/test-2.log 2>&1` (1/1 Passed) | 0 | `test-2.log` |
| 10 | `PYTHONPATH=$PWD/tests QT_QPA_PLATFORM=offscreen python3 logs/repro-1.py $PWD/build/zene <m0-train-60>/fixtures/lua logs/capture-2 > logs/repro-3.log 2>&1` | 0 | `repro-3.log`, `capture-2/pattern-editor.png` |
| 11 | `PYTHONPATH=$PWD/tests QT_QPA_PLATFORM=offscreen python3 logs/repro-2-negative.py $PWD/build/zene <m0-train-60>/fixtures/lua > logs/repro-4.log 2>&1` | 1 | `repro-4.log` |
| 12 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-3.log 2>&1` | 0 | `gate-3.log` |
| 13 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> <unit> > logs/submit-2.log 2>&1` | 0 (`RESULT: PASS - submit`, working tree clean) | `submit-2.log` |

Run 10 printed `MAIN.LUA LOG: 'hello from util.lua, answer 42'`,
`ARRANGEMENT AFTER: ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']` (the same four
tracks as before the run), `PATTERNSTORE ROWS AFTER: (2, ['Kicker', 'util says 42'])`, the refusal
`require '../outside': '..' is not allowed in a module name` with both containers unchanged, and
`ARRANGEMENT AFTER track.add: [..., 'util says 42']`; it ends `=== PASS ===`. Run 11 ends
`FAIL: observed`, `- the sweep's expectation does not hold: the arrangement is ['TripleOscillator', 'Sample
track', 'Pattern 0', 'Automation track']`, `=== FAIL ===`. The capture `capture-2/pattern-editor.png`
(sha256 `34c511723cc67ea31f2ee9a6f895973a1a1b071dd7ebb03c03095acfb5a01fa0`) shows the Arranger holding those
four tracks and the Pattern Editor panel holding the rows `Kicker` and `util says 42`.

Command 3 is the positive control: it ends `=== PASS ===`. Command 4 is the negative control, the sweep's
expectation taken literally; it ends
`FAIL: observed - the sweep's expectation does not hold: the arrangement is ['TripleOscillator', 'Sample
track', 'Pattern 0', 'Automation track']` and `=== FAIL ===`. There is no product change in this closure to
revert, so those two runs are the red/green pair for the observation (not for a fix): the expected Arranger
row is red, the actual PatternStore row is green.

## Test matrix (what this closure can and cannot cover)

| path | expected | result |
|------|----------|--------|
| normal: `require('util')` from the fixture | module loads, returns `answer 42` | PASS (`repro-1.log`, run log carries `hello from util.lua, answer 42`) |
| the fixture's own write | one new PatternStore row named `util says 42` | PASS (`PATTERNSTORE ROWS AFTER: (2, ['Kicker', 'util says 42'])`) |
| the sweep's probe (Arranger) | no arrangement row, by contract | PASS (both `track.list` reads are the same four tracks) |
| failure: `require('../outside')` | refused, nothing added | PASS (`'..' is not allowed in a module name`; both containers unchanged) |
| the owner's expected outcome | reachable from Lua | PASS (`zene.command('track.add', ...)` → `[..., 'util says 42']`) |
| existing contract test | the binding still returns PatternStore row 0 | PASS (`ctest -R ScriptBindingsTest`, 1/1) |
| audio-thread constraints | not applicable: no process/render code touched | no product file changed |
| supported platforms | not applicable: no code changed, no header rebuilt | no build beyond the pinned test target |

Regression pair requirement (step 4b): **not applicable and not faked** — this closure changes no product
file, so `git diff -- <product files>` is empty and there is no patch to apply in reverse. No test was added,
weakened or skipped.

## Collateral damage

None: no product file changed, so old projects, saved data and the ControlCommandsSnapshot canary are
untouched. No control command was added. Nothing new runs on the audio thread. The only new repository file
is this report.

**Not verified.** The sweep harness itself was not re-run end to end (its fixtures and expectations live
outside this repository); its fixtures were read and driven through this worktree's `build/zene`, and its
recorded observations were read, not regenerated. The GUI capture used `QT_QPA_PLATFORM=offscreen`, so it
shows the shell's layout and state, not a physical screen (`capture-2/pattern-editor.png`), and the file
dialog of File > Run Script... was not clicked through — the driver invoked the same `script.run` the menu
handler invokes with the chosen path.

## Other findings

- `docs/specs/AGENT-SURFACE-INVENTORY.md:127` describes this binding as "Add an instrument track
  (headless)" among pattern rows. Accurate, but the phrase invites an arrangement-track expectation.
  Documentation is outside this finding's scope and an edit would not change the behaviour under test.
- Two earlier reports on sibling branches reach the same verdict for the same reading
  (`docs/qwen-fixes-2026-10/cluster-gui-1201-session-a-lua-script-can-require-a-sibli-e7d694fc07a6.md`,
  `cluster-gui-1129-session-b-undo-after-run-script-b24-34b5e30a245f.md`); this report's evidence is its own.
- The Pattern Editor rows are only visible when the shell's Pattern Editor panel is open (bottom tab). A
  session-view check that wants to see PatternStore rows must open that panel or read
  `patternStore:track(i):name()`, as `repro-1.py` does.

## Self-check

Answers the ASK items printed by `submit_check.py` (`logs/submit-1.log`; re-run in `logs/submit-2.log`).

**? The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Not applicable by verdict, and not faked. This closure changes no product file: `git diff --stat HEAD -- src
include tests > logs/diff-1.log` printed nothing and returned `DIFF_EXIT=0` (0-byte log, read this
session). There is therefore no product patch to revert in step 4b's sense. The red/green pair this closure
does have runs the sweep's own fixture and observation:

| run | what it asserts | command | EXIT |
|-----|-----------------|---------|------|
| green | the row lands where the fixture asks (`patternStore:track(i):name()`) and the Arranger is untouched | command 10 (`repro-3.log`) | 0 |
| red | the sweep's literal expectation (an Arranger row named `util says 42`) | command 11 (`repro-4.log`) | 1 |

The only candidate regression test would assert the sweep's expectation, i.e. that
`patternStore():addInstrumentTrack()` grows `track.list`. That test would fail against the documented
contract and would contradict the existing pinned test `ScriptBindingsTest::instrumentTrackWrapper`
(`tests/src/core/ScriptBindingsTest.cpp:322-340`), which passed this session: command 9, 1/1 Passed,
`EXIT=0` (`test-2.log`). Adding it would pin the sweep's mistake, which is the "wrong test" the procedure
warns about. No test was added, changed, weakened or skipped.

**? The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it
uses).**
The driver's only synchronisation is the control socket's request/reply correlation by monotonically
increasing request id (`client.call(next(ids), ...)`) plus `H.wait_ready(instance, client, None)`, which
waits for the registry's ready state, not for a duration; `script.run` is synchronous and returns the run
log in its own reply, so each observation is read after the reply that produced it. No `sleep`, no timeout
assertion and no clock value appears in `repro-1.py`/`repro-2-negative.py`; the waits are bounded only to
avoid hanging a failed run. The pinned `ScriptBindingsTest` slot is a QTest with no timing either. The
screenshot is requested after the `window.toggle` reply, and the driver checks the file exists and is
non-empty, not how long the render took.

**? The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
consistent.**
No fix was made because the behaviour is the documented one. The family was still walked end to end, and
every path into `ScriptCommand::Type::AddInstrumentTrack` targets the same container:
`src/core/ScriptBindings.cpp:923` (the binding) and `:945` (`LuaPatternStore`'s helper used by
`addPattern`) both enqueue that command; `src/core/ScriptEngine.cpp:526-528` is its single apply site
(`Track::create(Track::Type::Instrument, Engine::patternStore())`); the readback in
`src/core/ScriptBindings.cpp:925-927` and the probe in `src/core/ScriptEngine.cpp:850-858` index
`Engine::patternStore()->tracks()`, the same container the track was created in; the declaration
`include/ScriptEngine.h:162` names the pattern store; the GUI refresh
`src/core/ControlTrackCreation.cpp:59-64` updates the Pattern Editor precisely when the container is
`Engine::patternStore()`. Nothing in the family addresses the Song, which is the other container and has its
own verb (`track.add`, exercised in command 10). So there is no inconsistent sibling left to fix.

**? No collateral damage: old projects and saved data still load as before, and any limit or check you added
does not hit other callers that legitimately exceed it.**
No product file, header, project format, control command or audio-thread code changed (`diff-1.log` empty),
so load/save paths, undo steps and the ControlCommandsSnapshot canary are identical to the branch base; the
gate's `no-upstream-regression` and `no-tautology` items pass (command 12, `gate-3.log`, `RESULT: PASS`).
No limit or check was added.

**? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
shows it.**
FALSE-POSITIVE, evidenced by the code read this session: `src/core/ScriptEngine.cpp:526-528` (single apply
site, `Engine::patternStore()`), `include/ScriptEngine.h:162` (declaration: "create an instrument row in the
pattern store"), `src/core/ScriptBindings.cpp:920-927` and `:942-947` (both enqueues, readback from
`trackAt(patternTrackCount() - 1)`), `src/core/ScriptEngine.cpp:850-858` (the readback indexes the same
container), `include/PatternStore.h:58-64` (class contract: PatternStore tracks are not Song-Editor
PatternTracks), `src/core/ControlTrackCreation.cpp:59-64` (the GUI refreshes the Pattern Editor only for
that container), and the fixture itself:
`<m0-train-60>/fixtures/lua/main.lua` calls `zene.song():patternStore():addInstrumentTrack()` and never the
Song. Command 10 shows the contract holding on the running binary; command 11 shows the sweep's contrary
expectation red.
