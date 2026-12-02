NEEDS-CONTEXT

# gui-1201: Auto-Master exports candidates without applying one

## Verdict reasoning
The observed behaviour is real but it is the documented, intended wave-1 contract. The finding's *expected*
outcome (candidate scores in the UI, and the chosen candidate applied to the master chain) is a new feature
that conflicts with that contract. Delivering it is a product/design decision, so no code was changed.

## Evidence (read this session)
- `src/core/ControlCommandsMasteringRun.cpp:419-420` - description: "The session is not modified: the run
  renders a copy of it, so nothing in the project changes."
- `src/core/ControlCommandsMasteringRun.cpp:432-433` - "Names no best candidate: there is no validated
  preference scorer, so the choice is the user's."
- `docs/AUTO-MASTERING.md:9-15` - "No candidate is ranked, scored for preference, or called best".
- `docs/AUTO-MASTERING.md:347-358` - "No preference scorer, no ranking, no best"; "No pick-log"; "No GUI
  beyond reachability ... no candidate list panel, no A/B player".
- `docs/KNOWN-LIMITATIONS.md:1776-1788` - the run is a child process on a serialised copy, "nothing in the
  interface masters anything: there is no Export-dialog mastering mode, no candidate list panel and no A/B
  player"; no level-matched A/B, no pick-log.
- Search for an apply path: `multi_grep "mastering.apply"` over *.cpp/*.h/*.md returned 0 matches. The
  mastering command family is the three ids `mastering.list_candidates`, `mastering.get_state`,
  `mastering.run` (`docs/reports/LANE-STATE-MASTERING-SURFACE.md:247`). There is no apply command.

## Why this is not fixable under this job's rules
- "Apply the chosen candidate to the master chain" needs (a) a way to choose (no candidate panel exists),
  (b) a mapping from the offline `MasteringChain` (gain, optional dynamics, limiter, true-peak trim) to
  live master-bus effects, and (c) an undoable write to the project. None exists; (b) is a design choice.
- The natural entry point is a new control command (e.g. an apply verb). The job forbids adding control
  commands for a bug fix (it moves the ControlCommandsSnapshot canary).
- "Candidate scores" contradicts the documented decision not to score or rank for preference. Measured
  per-candidate metrics (LUFS-I, short-term max, dBTP, verdicts) are already produced and appear in the
  report; only preference scores are absent, by design.

## Questions for the owner
1. Is apply-to-master-chain wanted for the next wave? If so, which live effects represent a candidate,
   and may a new control command be added (with the snapshot canary update)?
2. Should "Compare candidates and choose one" mean a GUI candidate panel showing measured metrics (no
   preference score), with the choice applied as one undo step?
3. Alternatively, should the expected-use text for this control be corrected to match wave 1?

## Commands run
No build or test was run: no code was changed, so there is no red/green pair. Verdict rests on the
code/doc reading above (file:line citations read with the Read tool this session).

## Other findings
None.

## Self-check
- Verdict backed by evidence seen this session: yes (citations above).
- No regression test: none claimed, as no fix was made.
- No control command added; no gate limit touched.
- Regression test red/green: not applicable, no product change (NEEDS-CONTEXT). The submit check's
  "tests added or changed" FAIL is expected for this verdict; adding a test for behaviour the docs declare
  intended would be a test of a feature that does not exist.
- Determinism: no test added.
- Fix at cause / callers and siblings: no fix; the sibling mastering commands (`list_candidates`,
  `get_state`, `run`) were checked and none applies a candidate.
- Collateral damage: none, nothing changed (`git status` clean after commit).
- Intended contract that shows the observed behaviour is by design: `ControlCommandsMasteringRun.cpp:419-420`,
  `docs/AUTO-MASTERING.md:347-358`, `docs/KNOWN-LIMITATIONS.md:1786-1788`.
- `submit_check.py` ran with EXIT=1 (only the tests-changed item), `feature_check.py` gates PASS.

Delegation: none. The session needed only reading a few documented lines and a search; no build or test was
run, so there was nothing for Haiku to run.
