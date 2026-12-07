ALREADY-FIXED

# Cluster 5714: removing a regular send reported an inverse that ignored its amount

## Verdict

ALREADY-FIXED on this branch. The finding was real at the revision the patrol read, and the
branch already carries its fix (commit `0287604cf5`, "fix: correct send removal inverse
contract (cluster new-p10-34)", merged into the line by `23e40438b7`; the line's tip before
this job's commits was `23cd3568d9`). What was missing was a test that pins the one number
the finding is about - the removed send's amount - so this report adds it and proves it
catches the bug.

## Evidence (all read or run in this session)

- **The bug as the patrol saw it.** In the parent of `711af76a66`,
  `removeRegularSend` reported `mixer.route_to` with the captured amount:

  ```
  git show 711af76a66^:src/core/ControlCommandsMixerRoutes.cpp | nl -ba | sed -n '282,288p'
     282  QJsonObject transaction = transactionPayload(before,
     283      QStringLiteral("mixer.route_to"),
     284      QJsonObject{{QStringLiteral("channel"), channelIdOf(ends.from)},
     285          {QStringLiteral("to"), channelIdOf(ends.to)},
     286          {QStringLiteral("amount"), static_cast<double>(amount)},
     287          {QStringLiteral("pre_fader"), preFader}},
     288      true,
  ```

  The finding's line numbers (282-288) name exactly this block. Why it was wrong: the
  `mixer.route_to` argument schema has `channel`, `to`, `pre_fader` only - no `amount`
  (`src/core/ControlCommandsMixerRoutes.cpp:442-446`), and the handler writes a routing at
  unity regardless (`src/core/ControlCommandsMixerRoutes.cpp:136-138`). So the reported
  inverse could not carry the amount at all: it was refused by the registry's
  schema validation before the handler ran.
- **The fix that is already in the tree.** `removeRegularSend` now captures amount,
  pre-fader flag, pan, enabled state, pan automation mode and attached pan clips, and its
  journal step re-creates the send with the captured amount
  (`src/core/ControlCommandsMixerRoutes.cpp:314-336`); the inverse it reports is
  `control.undo` with empty arguments (`src/core/ControlCommandsMixerRoutes.cpp:345-350`),
  i.e. "apply the recorded step" instead of a command that cannot express the amount.
- **History.** `git log --oneline -12 -- src/core/ControlCommandsMixerRoutes.cpp` shows
  `0287604cf5 fix: correct send removal inverse contract (cluster new-p10-34)` and
  `23e40438b7 Merge bugs/qwen-new-p10-34` above it; `git show 0287604cf5 --` is the
  change from the `mixer.route_to` block above to the `control.undo` payload.
- **The new guard.** `tests/src/core/MixingRoutingTest.cpp:272-303`,
  `removingThenUndoingSendRestoresItsAmount`: create a `mixer.send_to` ch-1 -> ch-3 with
  amount 0.5 and `pre_fader` true, remove it with `mixer.route_remove`, read the recorded
  `inverse` (op + args), replay it through the registry, and require the send back with
  amount 0.5 (not a routing's 1.0) and the pre-fader flag. The same file registers the area;
  it is listed in `tests/fork-sources.txt`, so no registration entry changed.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/5714.r1/logs)

Builds ran from the worktree root, `ctest` from `build/tests`. `cmake --build build
--target MixingRoutingTest -j4` is the target that carries the test and the library it links.

| Purpose | Command | Exit | Log / observation |
|---|---|---:|---|
| Build with the branch's fixed code | `cmake --build build --target MixingRoutingTest -j4` | **0** | `build-1.log` |
| Run the family with the fixed code | `ctest -R MixingRoutingTest --output-on-failure` | **0** | `test-1.log` - `1/1 Test #281 ... Passed` |
| Run the new case alone | `./MixingRoutingTest removingThenUndoingSendRestoresItsAmount` | **0** | `test-case-1.log` - `PASS : MixingRoutingTest::removingThenUndoingSendRestoresItsAmount()` |
| Put the pre-fix inverse back (RED setup) and keep the patch | `git diff -- src/core/ControlCommandsMixerRoutes.cpp > .../logs/reintroduce-bug.patch` | **0** | `reintroduce-bug.patch` (24 lines) |
| Build with the pre-fix inverse | `cmake --build build --target MixingRoutingTest -j4` | **0** | `build-2-red.log` |
| **RED: replay the reported inverse** | `ctest -R MixingRoutingTest --output-on-failure` | **8** | `test-2-red.log` - `Totals: 14 passed, 2 failed`; `FAIL! : MixingRoutingTest::removingThenUndoingSendRestoresItsAmount() 'restored != nullptr' returned FALSE. (the reported inverse mixer.route_to brought no send back: args: unexpected property 'amount')` at MixingRoutingTest.cpp(299) |
| Restore the branch's code | `git apply -R .../logs/reintroduce-bug.patch` | **0** | `git diff --stat` then shows only `tests/src/core/MixingRoutingTest.cpp`; `git diff -- src/core/ControlCommandsMixerRoutes.cpp` is empty |
| Build with the fix restored | `cmake --build build --target MixingRoutingTest -j4` | **0** | `build-3-restored.log` |
| **GREEN: replay the reported inverse** | `ctest -R MixingRoutingTest --output-on-failure` | **0** | `test-3-restored.log` - `1/1 ... Passed` |
| Aggregate gate table | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **1** | `gates-1.log` - refused before any row: see Gates |

The RED step above is procedure 4b for a fix that is already committed: the product file's
own diff (pre-fix inverse) is `reintroduce-bug.patch`, `git apply -R` is the restore, and the
exit codes are 8 (without the fix, the test fails) and 0 (with it, the test passes). The
product file ends byte-identical to HEAD; the commit holds the test and this report only.

## Gates

`feature_check.py` did not print a table and exited 1: to compare the complexity and
file-length ratchets with the base it runs `git -C ~/.local/share/zene-bunny-fix/qwen/
gate-baselines/tree checkout -q --detach 23cd3568d9...`, which the lane guard refuses, and
the cache directory is on a read-only mount (`mount` shows
`/dev/nvme0n1p2 on /home/kruzzzzy/.local/share/zene-bunny-fix type btrfs (ro,...)`;
`touch` in it returns `Read-only file system`). Exact output, `gates-1.log`:

```
bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12). Stage explicit paths and commit on your own branch only.
... CalledProcessError: Command '[... 'checkout', '-q', '--detach', '23cd3568d9...']' returned non-zero exit status 97.
```

I did not work around the guard. The same rows were run directly from the worktree
(`gates-rows.log`):

| Row | Command | Exit | Log |
|---|---|---:|---|
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 | `gate-fork-sources.log` |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 | `gate-all-sources-reproduce.log` |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 | `gate-no-upstream-regression.log` |
| check-namespace | `tests/scripted/check-namespace` | 0 | `gate-check-namespace.log` |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 | `gate-no-tautology.log` |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 | `gate-doc-figures.log` |
| unregistered-tests | `bash tests/unregistered-tests-gate.sh` | 0 | `gate-unregistered-tests.log` |
| file-length | `bash tests/file-length-gate.sh --check` | 0 | `gate-file-length.log` - `PASS (check mode: no regressions; baseline not written)`, no item for `tests/src/core/MixingRoutingTest.cpp` |
| complexity | `bash tests/complexity-gate.sh --check` | **2** | `gate-complexity.log` - `complexity-gate: lizard is not installed`; unmeasured, see Self-check |

The two ratchet rows only fail on an item that is new in a file this branch changed. This
branch changes one source file, `tests/src/core/MixingRoutingTest.cpp`; the file-length row
lists no item for it, and the complexity row produced no items at all because `lizard` is
absent.

## Self-check

- **Fails without the fix, passes with it.** RED `ctest` EXIT 8 (`test-2-red.log`, the
  pre-fix inverse restored), GREEN EXIT 0 (`test-1.log`, `test-3-restored.log`). The failing
  assertion names the cause: `the reported inverse mixer.route_to brought no send back: args:
  unexpected property 'amount'`.
- **Deterministic.** No sleeps, no timing, no races: the case drives the registry in-process,
  sets amount 0.5 and `pre_fader` true explicitly, and reads the recorded inverse from
  `control.transactions`. Nothing depends on the clock or on scheduling.
- **Cause and completeness.** The inverse contract of `mixer.route_remove` for a regular send
  is the one the finding names; its sibling paths were checked and are consistent with the
  same contract: `removeSidechainSend` reports `mixer.sidechain_to` with the captured amount
  and tap point (`src/core/ControlCommandsMixerRoutes.cpp:281-296`, its own undo step
  re-creates the route with both), and the create/overwrite path reports an inverse whose
  mechanism string says the recorded step writes the captured amount and pre-fader flag back
  (`src/core/ControlCommandsMixerRoutes.cpp:159-175`). No product code changed in this job,
  so no caller can have drifted. One sibling weakness is listed under Other findings.
- **No collateral damage.** No product file changed: the diff is one test file plus this
  report. Old projects, saved data, the wire surface, the undo stack and the audio thread are
  untouched; no command was added or altered, so the ControlCommandsSnapshot canary is
  unchanged.
- **ALREADY-FIXED evidence.** The pre-fix block at
  `git show 711af76a66^:src/core/ControlCommandsMixerRoutes.cpp` lines 282-288 (the finding's
  own lines) versus the fixed pair `src/core/ControlCommandsMixerRoutes.cpp:314-336` (the
  journal step writes the captured amount) and `:345-350` (the inverse is `control.undo`
  with no args), introduced by `0287604cf5`.
- **Complexity.** `lizard` is not installed in this lane (`gate-complexity.log`), so the gate
  is unmeasured, not red. It does scan `tests/` (a cached base listing carries
  `new function over target: dotCentreAlong@tests/src/gui/XyPadPairTest.cpp`), so the added
  case was counted by hand: one ternary, one `&&` and one `if` over a base of one - CCN
  about 4, against the limit of 10 - and no new file was added (the file is 544 physical
  lines, 33 of them new, and the file-length ratchet lists no item for it).
- **Realtime.** Nothing added runs on the audio thread: the change is a Qt test case; the
  product's undo closures it exercises run on the UI thread through the control registry.
- **Gates.** The aggregate `feature_check.py` row is the only FAIL in
  `submit_check.py` (`submit-1.log` and `submit-2.log`, both EXIT 1), and it is the lane's
  environment, not the patch: the script's own `git checkout --detach` in
  `~/.local/share/zene-bunny-fix/qwen/
  gate-baselines/tree` is refused by bunny-guard (exit 97) and that directory is on a
  read-only mount, so its base-listings cache cannot be written either. Every row it runs
  was run directly and is listed under Gates: eight PASS, and complexity is unmeasured
  because `lizard` is not installed. Nothing in this patch is a new complexity or
  file-length item.

## Other findings

- `handleRouteWrite`'s inverse for a route that already existed is
  `mixer.send_to` / `mixer.route_to` with `{channel, to}` only
  (`src/core/ControlCommandsMixerRoutes.cpp:159-167`), so a client replaying that reported
  inverse would write the command's default amount (1.0 / pre-fader false) rather than the
  captured before-state; the recorded journal step it describes is exact. Same family as
  this finding (a reported inverse that does not reproduce the `before` block), different
  command path, not touched here.

## Files committed

- `tests/src/core/MixingRoutingTest.cpp` (the new case; already in `tests/fork-sources.txt`)
- `docs/qwen-fixes-2026-10/cluster-5714.md`
