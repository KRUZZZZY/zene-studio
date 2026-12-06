FALSE-POSITIVE

# Cluster 1659 — `addPattern()` stops adding patterns after the first

## What the finding is right about

`src/core/ScriptBindings.cpp:935-963` (`LuaPatternStore::addPattern()`) does exactly what the finding describes:
it adds the store's first track only when the store has no track, adds a pattern track only when the Song has no
pattern (`if (engine->patternCount() == 0)`), and then returns the newest pattern's clip on the newest store track.
Because adding the store's first track makes LMMS create pattern 0 implicitly
(`PatternStore::updateAfterTrackAdd`, `src/core/PatternStore.cpp:76-81` → `Song::addPatternTrack`,
`src/core/Song.cpp:1480-1484`), the second `addPattern()` call runs no command and returns the same pattern column.

## Why that is the intended contract, not a defect

1. **It was introduced deliberately.** Commit `c23f99e3f3893cf45a39b5d7991905c071bae528` (2026-09-08, "ScriptBindings:
   Fix track rename and pattern clip targeting") says: "Fix PatternStore:addPattern(): adding the first track to the
   store makes LMMS create pattern 0 implicitly (PatternStore::updateAfterTrackAdd), so adding another pattern track
   shifted the clip index and the script wrote to a clip no test could see. Reuse the existing pattern and return the
   clip on the newest track." The behaviour the finding asks to change is the fix that commit shipped.
2. **Four tests pin it.** `tests/src/core/ScriptBindingsTest.cpp:851-855` asserts the second `addPattern()` returns
   pattern 0 on track 1 and `tests/src/core/ScriptBindingsTest.cpp:849` that `patternCount()` stays 1;
   `tests/src/core/ScriptEngineTest.cpp:324-347`, `:360-374`, `:381-397` and `:402-425` assert the same through the
   three example scripts (`song->countTracks(Track::Type::Pattern) == 1`, notes in `getClip(0)`).
3. **Three shipped example scripts depend on it.** `data/scripts/create-pattern.lua:11-16`,
   `data/scripts/generative-bass.lua:10-14` and `data/scripts/midi-router.lua:12-20` each add their track(s) — which
   creates pattern 0 — and then call `addPattern()` to get the clip they fill. Returning that pattern's clip is what
   those scripts mean; `addPattern()` is their "give me the clip to write into" call.
4. **Creating an additional pattern is a separate, planned capability.** `docs/specs/AGENT-SURFACE-INVENTORY.md:125`
   lists `lmms.patternStore():addPattern()` as "Create a new pattern clip" (exists); `:127` lists "Pattern editor: new
   pattern / clone pattern" as GUI-only, with the planned binding `lmms.pattern.add()`. The gap the finding points
   at is a missing additive binding, not a defect in `addPattern()`.
5. **The prescribed change is breaking by the project's own policy.** `docs/LUA-COMPATIBILITY-POLICY.md:63`: "A
   change that could break a working script is a **major** change and must bump `ZENE_LUA_API_VERSION_MAJOR`". Moving
   notes from pattern 0 to a new pattern 1 changes where a working script's notes land, so the finding's fix cannot
   be made quietly inside a bug-fix job.

## The experiment: the prescribed fix is a design change, with collateral damage

To decide with evidence rather than by reading, I wrote the regression test the finding implies, implemented the
finding's fix ("create a new pattern for each call"), and ran the suites. Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/1659.r1/logs/`.

| # | command | EXIT | result |
|---|---|---|---|
| 1 | `cmake --build build --target ScriptBindingsTest -j4` (test added, product unchanged) | 0 | `build-1-red.log` |
| 2 | `cd build/tests && ctest -R "^ScriptBindingsTest$" --output-on-failure` | 8 | `test-1-red.log`: `FAIL! : ScriptBindingsTest::addPatternAddsANewPatternPerCall() ... Actual (clip.patternIndex()): 0 Expected (i): 1` and `FAIL! : patternStoreWrapper() ... Actual (secondClip.patternIndex()): 0 Expected (1): 1` |
| 3 | fix applied in `src/core/ScriptBindings.cpp`: `cmake --build build --target ScriptBindingsTest -j4` | 0 | `build-2-green.log` |
| 4 | `cd build/tests && ctest -R "^ScriptBindingsTest$" --output-on-failure` | 0 | `test-2-green.log`: 100% tests passed |
| 5 | `cd build/tests && ./ScriptBindingsTest addPatternAddsANewPatternPerCall` | 0 | `test-3-green-single.log`: `PASS : ScriptBindingsTest::addPatternAddsANewPatternPerCall()` |
| 6 | `cmake --build build --target ScriptEngineTest ScriptStabilisationTest -j4` | 0 | `build-3-family.log` |
| 7 | `cd build/tests && ctest -R "^(ScriptBindingsTest\|ScriptEngineTest\|ScriptStabilisationTest)$" --output-on-failure` | 8 | `test-5-family.log`: four NEW failures — `testCreatePatternScript` `song->countTracks(Track::Type::Pattern)` 2 vs 1 (`ScriptEngineTest.cpp:341`), `testCreatePatternUndo` 0 vs 16 notes (`:373`), `testGenerativeBassScript` 0 vs 128 (`:394`), `testMidiRouterScript` 0 vs 2 (`:423`) |

Step 7 is the point: the finding's fix creates an empty pattern 0 ahead of the filled one, so every script that adds
a track and then asks `addPattern()` for a clip starts writing into a different pattern. That is a user-visible
contract change; the four failures and the three shipped examples are not stale expectations, they are the evidence
that the current behaviour is the contract.

## Restored: no product change, tree verified

| # | command | EXIT | result |
|---|---|---|---|
| 8 | `git checkout -- src/core/ScriptBindings.cpp tests/src/core/ScriptBindingsTest.cpp` then `git status --porcelain` | 0 | empty output |
| 9 | `cmake --build build --target ScriptBindingsTest ScriptEngineTest ScriptStabilisationTest -j4` | 0 | `build-4-restored.log` |
| 10 | `cd build/tests && ctest -R "^(ScriptBindingsTest\|ScriptEngineTest\|ScriptStabilisationTest)$" --output-on-failure` | 8 | `test-6-restored.log`: `ScriptBindingsTest` PASS, `ScriptStabilisationTest` PASS; only the pre-existing `ScriptEngineTest::testInstrumentParameterReadWrite()` fails (`Actual "dummy" vs Expected "TripleOscillator"`, `tests/src/core/ScriptEngineTest.cpp:645`), recorded on a clean checkout in `docs/bunny-fixes-2026-10-05/script/batch-01.md` |
| 11 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log`: all eight rows PASS, `RESULT: PASS` |

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** Not applicable:
  the verdict is FALSE-POSITIVE, so there is no product change and no committed regression test. The test I wrote to
  test the finding's premise did behave correctly while the experiment ran: EXIT=8 on the unmodified product
  (`test-1-red.log`, steps 1-2) and EXIT=0 with the prescribed fix (`test-2-green.log`, steps 3-4); I removed it
  together with the product change in step 8. Its four dependent failures are the evidence above (step 7).
- **"The test is deterministic: no wall-clock timing, sleeps or races."** The experiment's test drove
  `LuaPatternStore::addPattern()` through the command queue and read pattern/track indexes plus
  `ScriptEngine::pendingCommandCount()`; it used no timers, sleeps or threads. Nothing of it is committed.
- **"The fix is at the cause and complete: every caller and sibling of what you changed was checked."** There is no
  product change. The callers I checked are the two Lua entry points (`LuaPatternStore::addPattern`,
  `LuaSong::addPattern` at `src/core/ScriptBindings.cpp:987-990`, which delegates), the three example scripts and the
  four tests listed above. `grep` shows no other caller of `addPattern` in `src/` outside the Lua registration
  (`src/core/ScriptBindings.cpp:425`, `:431`).
- **"No collateral damage: old projects and saved data still load as before."** Nothing in the product changed, so
  loading and saving are untouched by this job. The branch's only commit is this report.
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
  it."** `src/core/ScriptBindings.cpp:935-963` with its comment; commit `c23f99e3f3893cf45a39b5d7991905c071bae528`
  (its message states the reuse is the fix); `tests/src/core/ScriptBindingsTest.cpp:851-855` (pinned);
  `data/scripts/create-pattern.lua:11-16` (shipped usage); `docs/specs/AGENT-SURFACE-INVENTORY.md:125` vs `:127`
  (the "new pattern" capability is separate and planned as `lmms.pattern.add()`);
  `docs/LUA-COMPATIBILITY-POLICY.md:63` (the prescribed change is a major API change).

## Other findings

- The capability the finding really wants — a Lua call that creates an *additional* pattern column — does not exist
  today: `docs/specs/AGENT-SURFACE-INVENTORY.md:127` records "Pattern editor: new pattern / clone pattern" as
  GUI-only with the planned binding `lmms.pattern.add()`. Adding it is an additive (MINOR) API change
  (`docs/LUA-COMPATIBILITY-POLICY.md:66-67`), a feature job rather than this fix. If the product decision is instead
  to change `addPattern()` itself, that decision needs a MAJOR version bump and rewrites of the three example scripts
  plus the four `ScriptEngineTest` cases listed above; the experiment above shows the exact breakage to schedule.
- `ScriptEngineTest::testInstrumentParameterReadWrite()` fails in this environment on a clean checkout
  (`Actual "dummy" vs Expected "TripleOscillator"`, `tests/src/core/ScriptEngineTest.cpp:645`) because no instrument
  plugin is available; unrelated to this cluster and already recorded in
  `docs/bunny-fixes-2026-10-05/script/batch-01.md`.
