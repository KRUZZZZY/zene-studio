FALSE-POSITIVE

# gui-1201: Auto-Master exports candidates without applying one

## Verdict reasoning
Every observation in the finding matches the documented, intended wave-1 contract: Auto-Master renders a
copy of the session, writes and measures candidate WAVs, leaves the project untouched, and deliberately
offers no preference score and no apply step. The finding's "expected" outcome (candidate scores, and the
chosen candidate applied to the master chain) is a feature request that contradicts that contract, not a
defect in the shipped behaviour. Luna's own doubt points the same way. Building it would also need a new
control command (forbidden for a bug fix) and a design for turning an offline chain into live master-bus
effects, so it is not a bug-fix-sized change.

## Evidence (read in the previous round and kept; nothing in the tree has changed since)
- `src/core/ControlCommandsMasteringRun.cpp:419-420` - "The session is not modified: the run renders a copy
  of it, so nothing in the project changes."
- `src/core/ControlCommandsMasteringRun.cpp:432-433` - "Names no best candidate: there is no validated
  preference scorer, so the choice is the user's."
- `docs/AUTO-MASTERING.md:9-15` - "No candidate is ranked, scored for preference, or called best".
- `docs/AUTO-MASTERING.md:347-358` - "No preference scorer, no ranking, no best"; "No pick-log"; "No GUI
  beyond reachability ... no candidate list panel, no A/B player".
- `docs/KNOWN-LIMITATIONS.md:1776-1788` - the run is a child process on a serialised copy; "nothing in the
  interface masters anything: there is no Export-dialog mastering mode, no candidate list panel and no A/B
  player"; no level-matched A/B, no pick-log.
- `multi_grep "mastering.apply"` over *.cpp/*.h/*.md returned 0 matches. The mastering command family is the
  three ids `mastering.list_candidates`, `mastering.get_state`, `mastering.run`
  (`docs/reports/LANE-STATE-MASTERING-SURFACE.md:247`); none applies a candidate.
- What the sweep saw is what the docs promise: a done task state, a report of five measured candidates with
  pass indicators (measured verdicts, not preference scores), and a dialog saying the session is not modified.

## Commands run
No build or test was run: no product code changed. The verdict rests on the file:line citations above, read
with the Read tool. No test added: a test pinning "does not apply a candidate" would only freeze the opposite
of the owner's stated wish, and the report is a claim-only closure for independent QA to check against the
cited contract.

## Other findings
- Feature request (not fixed here): the owner's expected use ("compare candidates, choose one, apply it to
  the master chain") is not implemented. It needs an owner design decision: which live effects represent a
  candidate, a candidate panel showing measured metrics (no preference score), an undoable apply, and a new
  control command with the ControlCommandsSnapshot canary update. Alternatively the sweep's expected-use
  text should be corrected to wave 1.

## Self-check
- Regression test red/green: not applicable, no product change; claim-only closure (FALSE-POSITIVE).
- Determinism: no test added.
- Fix at cause / callers and siblings: no fix; the sibling mastering commands were checked and none applies
  a candidate.
- Collateral damage: none, nothing in `src/` or `include/` changed (`git status` clean after commit).
- Intended contract showing the behaviour is by design: `ControlCommandsMasteringRun.cpp:419-420`,
  `docs/AUTO-MASTERING.md:347-358`, `docs/KNOWN-LIMITATIONS.md:1786-1788`.

Delegation: none. Only reading and searching a few documented lines was needed and no build or test was run,
so there was nothing for Haiku to run.
