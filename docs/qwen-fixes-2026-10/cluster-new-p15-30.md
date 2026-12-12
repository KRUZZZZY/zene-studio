FALSE-POSITIVE

# cluster new-p15-30: "Stem redo captures a raw `Song*`" (BUG 14)

new-p15-30: FALSE-POSITIVE

## Finding

`src/core/ControlCommandsStems.cpp:276-280` (historical line 267): the redo closure of
`stem.tracks_create` captures `Song* song` and later passes it to
`StemTrackBuilder::createStemTracks`. The finding says the pointer could dangle if the song is
replaced or destroyed while the undo action is still available.

## Evidence that the scenario cannot happen

1. **The song is never replaced.** `Engine::s_song` is assigned only once, in `Engine::init`
   (`src/core/Engine.cpp:73`, `s_song = new Song;`). `Engine::getSong()` just returns that pointer
   (`include/Engine.h:71-74`). A product-wide fff search for `s_song` found no other assignment. The
   only other writer is a test (`tests/src/core/DeviceDspTestParts2.h:191-196`), which sets it to
   null for one synchronous handler call and then restores it. "New project" and "open project"
   reuse the same `Song` object: `Song::createNewProject` (`src/core/Song.cpp:1927`, call at
   `:1950`) and `Song::loadProject` (`src/core/Song.cpp:2053`, call at `:2140`) both call
   `clearProject()`. A comment inside it says so: "The Song object survives project replacement"
   (`src/core/Song.cpp:1774`).
2. **Replacing the project throws away the action.** `Song::clearProject()` ends with
   `Engine::projectJournal()->clearJournal()` (`src/core/Song.cpp:1917`). That function clears
   both stacks, `m_undoCheckPoints` and `m_redoCheckPoints` (`src/core/ProjectJournal.cpp:439-443`).
   The closure is stored only there: `control::addUndoStep` → `ProjectJournal::addJournalAction`
   pushes it onto `m_undoCheckPoints` (`src/core/ControlReversibility.cpp:147-152`,
   `src/core/ProjectJournal.cpp:314-329`). So a stem redo can never run against a different
   project.
3. **The song outlives the action.** `Engine::destroy` calls `stopAllJournalling()`
   (`src/core/Engine.cpp:99`) and `clearProject()` (`:114`). It then deletes the journal, and every
   closure with it, at `deleteHelper( &s_projectJournal )` (`:129`). Only after that does it delete
   the song (`deleteHelper( &s_song )`, `:131`). `deleteHelper` sets the pointer to null before
   deleting (`include/Engine.h:134-139`). No redo can run after the journal is gone.

The captured `Song*` is therefore the process-lifetime singleton, which outlives every journal
entry. The intended contract is "one Song per engine lifetime, journal cleared on every project
replacement". Changing the capture would change no behaviour, so I made no product change.

## Commands and results

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-30 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-30.r1/logs/gates-1.log 2>&1; echo EXIT=$?`
  → `EXIT=0`. All eight rows PASS (fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures, complexity, file-length), `RESULT: PASS`.
- No build or test was run: this verdict changes no product code, so there is no regression test.

Delegation: Sonnet and Haiku were unavailable (plan limit) this session. I did not use the DeepSeek
worker: the job was reading code, about ten fff searches and line-range reads, with no build, test
or mechanical edit to hand off.

## Self-check

- Verdict backed by code: yes. See the file:line citations above (Engine.cpp:73/99/114/129/131,
  Song.cpp:1917/1950/2140, ProjectJournal.cpp:439-443, ControlReversibility.cpp:147-152).
- Product code changed: none. Only this report is committed.
- Tests added or skipped: none added (FALSE-POSITIVE, no fix). No `QSKIP`/`QEXPECT_FAIL` introduced.
- Gates: feature_check EXIT=0, RESULT: PASS (log `gates-1.log`).
- Control commands added: none. The ControlCommandsSnapshot canary is untouched.
- Proof manifest: `logs/proof.json` with `code-reference` artifacts and the gate log.
- ASK "regression test fails reverted / passes with fix": not applicable. The verdict is
  FALSE-POSITIVE, no product code changed, so there is nothing to revert (`git diff` from base
  34b5e30a24 touches only this report).
- ASK "test is deterministic": not applicable, no test was added.
- ASK "fix at the cause, callers and siblings consistent": no fix. I checked the one path that
  could replace the song: the only `s_song` assignment (Engine.cpp:73), the two project-replacement
  paths (Song.cpp:1950, :2140, both through `clearProject`, which clears the journal at :1917), and
  teardown order (Engine.cpp:129 before :131).
- ASK "no collateral damage": no product, data or format change, so old projects load exactly as
  before.
- ASK "FALSE-POSITIVE code or contract": `src/core/Engine.cpp:73,129,131`,
  `src/core/Song.cpp:1774,1917`, `src/core/ProjectJournal.cpp:439-443` (see Evidence above).
- submit_check: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p15-30 > logs/submit-1.log 2>&1` → EXIT=0, `RESULT: PASS - submit`.

## Other findings

None.
