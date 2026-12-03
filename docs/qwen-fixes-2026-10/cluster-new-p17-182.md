FALSE-POSITIVE

# new-p17-182: "Punch recording keeps the old loop range after markers move"

The finding's premise is stale. Punch boundaries are not copied from the loop markers when the button is toggled. The punch range is the transport's own range, independent of the loop markers. A loop-marker move therefore has nothing to republish.

## Evidence (file:line, read this session)

- `src/gui/editors/SongEditor.cpp:899-902` states the contract: "the punch range is the transport's OWN range. Arming it writes transport.punch_set and never reads the loop markers".
- `src/gui/editors/SongEditor.cpp:908-934`, the toggle handler: it reads `timeline.punchBegin()/punchEnd()` (910-911). When no range exists it seeds from the play position, not the loop brace (912-918, comment "NOT at the loop brace. The two ranges are independent"). It then invokes `transport.punch_set`.
- `src/core/Timeline.cpp:81-88` (`setPunchRange`), `:90-95` (`setPunchEnabled`) and `:97-104` (`clearPunch`) write the separate members `m_punchBegin/m_punchEnd/m_punchEnabled`. They emit `punchChanged`, and `setLoopPoints` (`:55-63`) emits only `loopPointsChanged`.
- `src/core/Song.cpp:249-255`: the audio gate is republished from `Timeline::punchChanged` through `Engine::audioEngine()->setPunchWindow(punchArmed, punchBegin, punchEnd)`. Every change of the punch range itself already reaches the gate.
- `src/core/RecordOptions.cpp:205-224` restores the gate from the timeline's punch members, never from the loop points.
- Callers of `setPunchEnabled` in `src/`: only `ControlCommandsPunch.cpp:204` and the project load at `Timeline.cpp:150`. Nothing copies loop points into the punch range.
- Existing coverage of the independent range: `ArrangerTakePunchTest::thePunchRangeHasItsOwnHandlesAndArmControl` (`tests/src/gui/ArrangerTakePunchTest.cpp:230`) and `docs/050-features/Q050-147.md` (L03).

## Commands

No product change, so no build or test was run for this verdict. Search and file reads only. I did not run feature_check.py.

Delegation: none. This was a read-only decision with no builds or tests to hand off.

## Gates

`python3 .../feature_check.py <worktree>` exited 1 (log `gates-1.log`). The checker crashed before any gate ran. It tried `git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...` and the session guard refused that command ("bunny-guard ... not allowed in a Bunny lane"). I did not work around the refusal. The commit changes only this report, so no complexity, file-length or registration item can be new. This is unverified by the tool.

## Self-check

- Regression test fails without the fix and passes with it: not applicable. The verdict is FALSE-POSITIVE, there is no product change, and no test was run.
- Deterministic test: no test was added.
- Fix at the cause and complete: no fix. I checked the siblings. Every writer of the punch members (`Timeline.cpp:81-104`, `ControlCommandsPunch.cpp:204`, load at `Timeline.cpp:150`) emits `punchChanged`, which `Song.cpp:255` publishes to the gate. `setLoopPoints` and `setLoopEnd` never touch punch state.
- No collateral damage: nothing in `src/` or in saved data changed.
- Verdict evidence: `src/gui/editors/SongEditor.cpp:899-918` is the intended contract, with the punch range independent of the loop brace and seeded from the play position. `src/core/Timeline.cpp:81-104` holds the separate punch members. `src/core/Song.cpp:249-255` republishes the gate on `punchChanged`.
