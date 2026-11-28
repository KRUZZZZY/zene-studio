FALSE-POSITIVE

new-p23-175: FALSE-POSITIVE

# Cluster new-p23-175: "ModMatrix uses 0 as a 'none' id, but 0 is the first valid source/target id"

## Verdict

The finding's premise is wrong. ModMatrix does not use 0 as the "none" id. Its
`NumericId` type defaults to `-1`, and `-1` is the only invalid value. `0` is the first
valid index and is never produced as a "missing" result. No product code was changed.

## Evidence (file:line, read this session)

- `plugins/SfzPlayer/sfizz/src/sfizz/utility/NumericId.h:53`: `int number_ = -1;`. The
  default-constructed id is -1. `NumericId.h:27-30`: `valid()` is `number_ != -1`.
- `plugins/SfzPlayer/sfizz/src/sfizz/modulations/ModMatrix.cpp:42`:
  `TargetId sourceDepthModId_ {};` is therefore -1, not 0, for a connection without a
  depth modulation.
- `ModMatrix.cpp:435`: `getModulation(sourcesPos->second.sourceDepthModId_)` is called
  with -1. `ModMatrix.cpp:380` guards with `validTarget(targetId)`, and
  `ModMatrix.cpp:492-495` implements it as
  `static_cast<unsigned>(id.number()) < targets_.size()`. -1 becomes 0xFFFFFFFF, which
  is never below `targets_.size()`, so `getModulation` returns `nullptr`. The first
  target's buffer is not read.
- `ModMatrix.cpp:187-196` (`findTarget`) and `:176-185` (`findSource`) return `{}` for a
  missing key, which is -1. `ModMatrix.h:168-169` `getModulationByKey` passes that to
  `getModulation`, which returns `nullptr` by the same `validTarget` check. This matches
  the documented contract at `ModMatrix.h:157` ("If the target does not exist, the
  result is null").
- `connect` (`ModMatrix.cpp:198-218`) also range-checks with unsigned compare, so a -1
  id returns false. Ids 0..N-1 come from `registerSource`/`registerTarget`
  (`ModMatrix.cpp:134`, `:161`), which use `size()` before `emplace_back`.
- The depth modulation is only registered when `sourceDepthMod` is set
  (`ModMatrix.cpp:212-213`), so an unset one stays at the -1 default.

No test was added or run: a FALSE-POSITIVE needs no regression test, and the verdict
rests on code reading only. I did not build or execute a runtime check, so the
behaviour above is read from the code, not observed.

## Self-check

- No product files changed; no build or test commands were run (EXIT codes: none).
- Gates: `feature_check.py` EXIT=1 and `submit_check.py` EXIT=1 (gates item FAIL). Cause is
  the environment, not the change: feature_check.py runs `git -C .../gate-baselines/tree
  checkout -q --detach 23cd3568d9...`, and the bunny-guard refused it ("not allowed in a
  Bunny lane"); it also hit the disabled-grep guard. Log: logs/gates-1.log. The commit
  adds only this markdown report, so no complexity or file-length item can be new. I did
  not work around the guard.
- Regression-test, determinism, fix-completeness and collateral-damage items: not applicable,
  no product change was made. Verdict evidence is the file:line list above.
- Unverified: runtime behaviour of `getModulationByKey` on a missing key (derived from code).

Delegation: none. The whole job was reading five short code ranges, which was smaller
than writing a request; no build or test was needed for a FALSE-POSITIVE.
