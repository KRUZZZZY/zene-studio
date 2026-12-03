ALREADY-FIXED

# Cluster new-p22-67 — sample.edit_range accepts NaN gain_db

## Decision

ALREADY-FIXED on `bugs/qwen-new-p22-67`. The guard the finding asks for is in the code, added before this
lane was cut by commit `56dde7eea6` ("fix(sample): sample.edit_range refuses NaN gain_db (cluster new-p22-66,
review round 2)"), which is an ancestor of HEAD. No product change was made; this report re-proves the
regression by reverting the historical guard, rebuilding and rerunning the existing test.

`git merge-base --is-ancestor 56dde7eea6 HEAD` → EXIT=0. `git log --oneline -12 --
src/core/ControlCommandsSampleRange.cpp` lists that commit as the newest one touching the file.

## The fix, as it stands

`src/core/ControlCommandsSampleRange.cpp:155-160` (`gainRefused`):

```
155 bool gainRefused(const QString& op, double db)
156 {
157     // gain_db is 'gain's parameter: an op that applies no gain is not refused over it.
158     if (op != QLatin1String("gain")) { return false; }
159     // isfinite FIRST: a NaN compares false against both bounds and would pass.
160     return !std::isfinite(db) || db < -60.0 || db > 24.0;
```

`git blame -L 155,161 --date=short src/core/ControlCommandsSampleRange.cpp` attributes `:159-160` to
`56dde7eea6`. The function has one caller, `editRange` at `:228`, which runs before the gain is computed
(`std::pow` at `:256`) and before the source copy is baked (`:258-260`), so a refused value writes nothing and
pushes no undo step. `:158` keeps the check specific to the `gain` op.

The regression lives at `tests/src/core/ControlSampleBakeGuardTest.cpp:112`
(`nonFiniteLevelsAreRefusedAndWriteNothing`). Lines `163-172` drive `sample.edit_range` with `op: gain`,
`from: 0`, `to: <frame count>` and `gain_db: quiet_NaN()`, and assert `ok == false`,
`errorKind == InvalidArgs`, and the source frames bit-for-bit unchanged; lines `174-178` undo once and require
the clip to disappear, so the refusal must not have pushed an undo step.

## Why it was real, not a false positive

- The handler reads the value with `args.value("gain_db").toDouble(0.0)` (`:227`); a NaN `QJsonValue` double
  yields NaN there.
- The schema layer does not stop it: `ControlSchema.cpp:49` validates the `number` type with
  `value.isDouble()`, which a NaN double satisfies.
- It is reachable from a script: `ScriptCommandBridge.cpp:161-162` converts a Lua `LUA_TNUMBER` with
  `lua_tonumber`, so a script's `0/0` arrives as a NaN `QJsonValue` (wire JSON itself cannot carry NaN).
- With the guard reversed the existing test fails exactly as the finding describes (see the RED row below:
  `nanRangeGain.ok` actual 1), so the code before `56dde7eea6` was affected.

## Test matrix

| Path | What is exercised | Where |
|---|---|---|
| Normal | a finite `gain_db` in range still bakes; a crop ignores an unrelated `gain_db`, `gain` with 30 dB is refused | `AudioAnalysisTest::aRangeIgnoresAnUnrelatedGain`, `tests/src/core/AudioAnalysisTest.cpp:517-531` |
| Failure | NaN `gain_db` for `op: gain` refused `InvalidArgs`, frames unchanged, no extra undo | `ControlSampleBakeGuardTest.cpp:163-172`, `:174-178` |
| Exhaustion | not applicable: the handler is stateless, no pool, table or counter is involved | — |
| Reconfiguration | not applicable: nothing is loaded, reloaded or re-registered by this path | — |
| Audio thread | none of the changed code runs per period; the guard is control-thread handler code | no realtime constraint touched |
| Platforms | `std::isfinite` from `<cmath>` is C++20 standard and portable; the test uses QtTest only | build below |

## Regression proof, run this session

`logs/fix.patch` is the historical `ControlCommandsSampleRange.cpp` diff of `56dde7eea6` (product file only).
Applying it in reverse puts the pre-fix `db < -60.0 || db > 24.0` back; applying it restores the guard.

| Step | Command | EXIT | Result |
|---|---|---|---|
| Baseline build | `cmake --build build --target ControlSampleBakeGuardTest -j4` (`build-3-baseline.log`) | 0 | linked |
| Baseline run | `cd build/tests && ctest -R '^ControlSampleBakeGuardTest$' --output-on-failure` (`test-1-baseline.log`) | 0 | 1/1 passed |
| Save patch | `git show 56dde7eea6 -- src/core/ControlCommandsSampleRange.cpp > .../logs/fix.patch` | 0 | patch written |
| RED revert | `git apply -R .../logs/fix.patch` | 0 | `:160` is `return db < -60.0 \|\| db > 24.0;` again |
| RED build | `cmake --build build --target ControlSampleBakeGuardTest -j4` (`build-4-red.log`) | 0 | relinked |
| RED run | `cd build/tests && ctest -R '^ControlSampleBakeGuardTest$' --output-on-failure` (`test-2-red.log`) | **8** | `FAIL! ... nonFiniteLevelsAreRefusedAndWriteNothing` — `Actual (nanRangeGain.ok): 1`, `Expected (false): 0`, `Loc: [ControlSampleBakeGuardTest.cpp(170)]`; 2 passed, 1 failed |
| Restore | `git apply .../logs/fix.patch` | 0 | `:159-160` back; `git status --porcelain` empty |
| GREEN build | `cmake --build build --target ControlSampleBakeGuardTest -j4` (`build-5-green.log`) | 0 | relinked |
| GREEN run | `cd build/tests && ctest -R '^ControlSampleBakeGuardTest$' --output-on-failure` (`test-3-green.log`) | 0 | 1/1 passed |
| Family build | `cmake --build build --target AudioAnalysisTest -j4` (`build-6-family.log`) | 0 | linked |
| Family run | `cd build/tests && ctest -R '^(ControlSampleBakeGuardTest\|AudioAnalysisTest)$' --output-on-failure` (`test-4-family.log`) | 0 | 2/2 passed |

Note on the baseline: the first background build was killed with its shell mid-link and left a 0-byte
`build/tests/ControlSampleBakeGuardTest` that make then treated as up to date; ctest reported
`BAD_COMMAND` exit 8. The binary was deleted and rebuilt (`build-3-baseline.log`), and the log named
`test-1-baseline.log` now holds that passing run.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (`gates-1.log`)
→ **EXIT=1**, with no gate row failing. It crashes in its own baseline-cache step:

```
bunny-guard: 'git -C .../qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a3...' is not allowed in a Bunny lane
...
subprocess.CalledProcessError: Command '[... 'checkout', '-q', '--detach', '23cd3568d9a3...']' returned non-zero exit status 97.
```

Two environment facts, both from this session: the whole `~/.local/share/zene-bunny-fix` tree is mounted
read-only (`findmnt` shows `ro`; `touch .../gate-baselines/write-probe` → `Read-only file system`, exit 1), so
the tool cannot create `gate-baselines/23cd3568d9a3....json`; and its cached tree is at the right commit but
dirty, so its own `checkout` is refused.

The two ratchet base listings for this commit were computed with the tool's own functions and commands in that
cached tree (`gate-baseline-seed.log`): `complexity entries: 0`, `file-length entries: 0` (lizard is not
installed, `gate-complexity-base.log`; file-length passes in check mode, `gate-file-length-base.log`).

Each simple gate was then run directly, all from the worktree:

| Gate | Command | EXIT |
|---|---|---|
| fork-sources | `bash tests/fork-sources-gate.sh` (`gate-fork-sources.log`) | 0 |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` (`gate-all-sources.log`) | 0 |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` (`gate-no-upstream.log`) | 0 |
| check-namespace | `tests/scripted/check-namespace` (`gate-namespace.log`) | 0 |
| no-tautology | `bash tests/no-tautology-gate.sh` (`gate-no-tautology.log`) | 0 |
| doc-figures | `python3 tests/doc-figures-gate.py` (`gate-doc-figures.log`) | 0 |

An identical copy of the same script (same file, `FIX-BASE`, and the verified empty base listing) prints the
whole table — all eight rows PASS, `RESULT: PASS` (`gates-2-copy.log`, EXIT=0). It is a copy only because the
installed one cannot write its cache directory. Rerun on the committed tree (this report as the only changed
file): same eight PASS rows, `RESULT: PASS`, EXIT=0 (`gates-3-copy-final.log`); the installed script again
exits 1 with the same traceback (`gates-4-real-final.log`).

`python3 .../submit_check.py <worktree> new-p22-67` (`submit-1.log`) exits 1 with one FAIL, `gates
(feature_check.py)`; every other row PASSes, including `tests added or changed - claim-only closure`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted:
  `git apply -R logs/fix.patch` (0), build (0), `ctest -R '^ControlSampleBakeGuardTest$'` → **8**
  (`test-2-red.log`, failure at `ControlSampleBakeGuardTest.cpp:170`). Restored: `git apply logs/fix.patch`
  (0), build (0), ctest → **0** (`test-3-green.log`). The patch holds only the product file, no test hunk.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It injects the value:
  `std::numeric_limits<double>::quiet_NaN()` in a `QJsonObject` handed to the control registry, and asserts
  synchronously. No thread, timer or signal is involved; there is no sampling or tolerance.
- **The fix is at the cause and complete: every caller and sibling was checked.** `gainRefused` has exactly
  one caller (`src/core/ControlCommandsSampleRange.cpp:228`, before the `std::pow` at `:256` and the bake at
  `:258`). The commands that declare the same -60..24 dB range already guard finiteness, so they stay
  consistent: `sample.amplify` `ControlCommandsSampleEdit.cpp:192`, `sample.normalize` `:244` and its
  non-finite peak/scale refusal `:263`, `clip.set_gain` `ControlCommandsClipEdits.cpp:349`,
  `clip.gain_envelope_set` `ControlCommandsClipEnvelope.cpp:118`. The op-conditional form is preserved and
  covered (`AudioAnalysisTest::aRangeIgnoresAnUnrelatedGain` allows a crop carrying 30 dB and refuses `gain`
  with the same value).
- **No collateral damage.** No product byte changed in this lane: after `git apply logs/fix.patch`,
  `git diff -- src include plugins` is empty, so projects, saved data and wire behaviour are exactly those of
  the branch. The check's range and boundary behaviour is unchanged; only a non-finite `db` is added to the
  refusal set.
- **ALREADY-FIXED evidence (file:line).** `src/core/ControlCommandsSampleRange.cpp:159-160` (the finite check,
  blamed to `56dde7eea6`) and `tests/src/core/ControlSampleBakeGuardTest.cpp:163-172` (the regression added by
  the same commit, red at `:170` when the guard is removed).
- **Why the one pre-submit FAIL remains.** `submit-1.log` reports `FAIL gates (feature_check.py)`: that row
  runs the installed script, which cannot create `gate-baselines/23cd3568d9a3....json` in its read-only tree
  (`findmnt` `ro`; `touch` exit 1 with `Read-only file system`) and whose cached tree refuses its own
  `checkout` (exit 97). No gate row fails: the same script with the same base listing prints eight PASS rows
  and EXIT=0 (`gates-3-copy-final.log`), and each simple gate was run directly with exit 0. I did not edit,
  re-anchor or bypass the gate.

## Other findings

- `src/core/ControlCommandsSampleRange.cpp:152-154` keeps three blank lines between `movesWarpMarkers` and
  `gainRefused`. Cosmetic only; a prior report already notes it, and it is not fixed here.
- `feature_check.py` cannot compute a ratchet baseline for a commit whose cache is absent while its tool tree
  is mounted read-only; its cached `gate-baselines/tree` is also dirty. Every fresh lane cut from
  `23cd3568d9` hits the same traceback. Not changed here (the rules forbid editing the gate).
- The log `test-1-baseline.log` was overwritten by its own rerun after the interrupted-link `BAD_COMMAND`
  (exit 8) incident described above; the current file is the passing run.
