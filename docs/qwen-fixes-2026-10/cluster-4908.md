ALREADY-FIXED

# Cluster 4908 — Redoing `vca.create` loses the group name

The finding is real as written, and this branch already carries the fix and its
regression test. The pre-fix redo closure was
`[mixerRef, id]() { if (...) createVcaGroup(QString(), id); }`; the current tree
captures `name` and passes it through. Commit `e0ae11ff28` ("fix(vca): preserve
create group name on redo", original Clef cluster 4908) is an ancestor of this
branch's HEAD `23cd3568d9a36b46186ada831ed4f536e29749f2`
(`git merge-base --is-ancestor e0ae11ff28 HEAD` → exit 0), and `git blame` puts
the fixed lines on that commit:

```text
$ git blame -L 157,161 --date=short src/core/ControlCommandsVca.cpp
bb13c5d1af (2026-09-14 157)   [mixerRef, id]() { mixerRef->deleteVcaGroup(id); },
e0ae11ff28 (2026-10-06 158)   [mixerRef, id, name]()
bb13c5d1af (2026-09-14 159)   {
e0ae11ff28 (2026-10-06 160)       if (mixerRef->vcaGroup(id) == nullptr) { mixerRef->createVcaGroup(name, id); }
bb13c5d1af (2026-09-14 161)   });
```

No product code was changed in this session: `git diff --exit-code --
src/core/ControlCommandsVca.cpp` exits 0 after the RED/GREEN reversal below.

## Where it lives

- `src/core/ControlCommandsVca.cpp:155-161` — `createGroup()`'s
  `control::addUndoStep(undo, redo)`: undo is `deleteVcaGroup(id)`, redo is
  `createVcaGroup(name, id)` with `name` read from the command arguments at
  `src/core/ControlCommandsVca.cpp:137`.
- `src/core/Mixer.cpp:1219` — `Mixer::createVcaGroup(const QString& name, int id)`;
  `src/core/Mixer.cpp:1236` substitutes `tr("VCA %1").arg(id)` only when the name
  is empty. Because the id is pinned by the undo step, an unnamed `vca.create`
  re-derives the same `VCA <id>` on redo, so the empty-name case was never a
  second defect.
- `tests/src/core/ControlVcaCommandsTest.cpp:591` —
  `redoingCreateRestoresTheRequestedName()` (created by `e0ae11ff28`); the
  assertion that catches the bug is at line 608.

## Completeness: every caller and sibling

Every `createVcaGroup` call in `src/` was listed (fff grep, worktree path):

| site | name argument | verdict |
| --- | --- | --- |
| `src/core/ControlCommandsVca.cpp:110` `restoreGroup()` (undo of `vca.remove`) | `snap.name` from `snapshotGroup` | consistent |
| `src/core/ControlCommandsVca.cpp:138` `createGroup()` (the command itself) | `args["name"]` | consistent |
| `src/core/ControlCommandsVca.cpp:160` redo of `vca.create` | captured `name` | the fix |
| `src/core/Mixer.cpp:1236` definition | empty → `VCA <id>` | consistent |

The sibling writer of a group's name, `vca.rename`
(`src/core/ControlCommandsVca.cpp:279-291`), captures both `previous` and `name`
and re-applies them by id at undo/redo time; it has the same shape as the fixed
redo and needs nothing. `vca.remove`'s undo goes through `restoreGroup`, which
re-applies the full snapshot including the name, so it was never affected.

## Test matrix

| path | case | evidence |
| --- | --- | --- |
| normal | named create → one undo → one redo: the group returns with the requested name | `redoingCreateRestoresTheRequestedName`, PASS (test-2-verbose.log) |
| pre-fix | same path with the `QString()` redo restored: fails with `"VCA 0"` vs `"Redo preserves this name"` | test-3-red.log, ctest exit 8 |
| failure | `createVcaGroup` returning `nullptr` on a taken id is still refused with `ControlErrorKind::Refused` (`ControlCommandsVca.cpp:139-146`); the redo closure guards with `vcaGroup(id) == nullptr` so a redo never doubles a live group | unchanged by the fix; read at the cited lines |
| exhaustion | group ids are the lowest unused index with no cap (`Mixer.cpp:1222-1230`); no limit was added by the fix | code read |
| reconfiguration | empty/unnamed create re-derives `VCA <id>` (id pinned); `vca.rename` undo/redo re-applies both names; the name round-trips through the `<vcagroup name=...>` save/load at `Mixer.cpp:3135-3137` | code read; `VcaGroupTest`, `MixerToolsTest` pass |
| audio thread | the closure body runs from `control.undo`/`control.redo` on the control thread, not `processImpl`/`play`; the fix is a `QString` copy capture taken at command time, with no allocation added to a render path | `git diff` of the fix is one lambda capture + one argument |
| platforms | plain `QString` copy and by-value capture; no Qt-6-only API, no POSIX call | Qt 5/6/MSVC-safe by inspection |

## Commands and exit codes (all run in this session)

Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-4908`.
Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/4908.r1/logs`.

```sh
# GREEN baseline, fix in place, binary rebuilt first
cmake --build build --target zene ControlVcaCommandsTest -j4        # EXIT=0  (build-1.log)
cd build/tests && ctest -R '^ControlVcaCommandsTest$' --output-on-failure
                                                                   # EXIT=0  (test-1.log, 1/1 Passed)
cd build/tests && ctest -V -R '^ControlVcaCommandsTest$'           # EXIT=0  (test-2-verbose.log)
#   PASS : ControlVcaCommandsTest::redoingCreateRestoresTheRequestedName()
#   Totals: 17 passed, 0 failed

# RED proof: the pre-fix line put back by editing the product file, then captured as a patch
git diff -- src/core/ControlCommandsVca.cpp > .../logs/reintroduce-bug.patch
                                                                   # EXIT=0  (reintroduce-bug.patch)
cmake --build build --target zene ControlVcaCommandsTest -j4        # EXIT=0  (build-2-red.log)
cd build/tests && ctest -R '^ControlVcaCommandsTest$' --output-on-failure
                                                                   # EXIT=8  (test-3-red.log)
#   FAIL! : redoingCreateRestoresTheRequestedName() Compared values are not the same
#   Actual (name): "VCA 0"   Expected: "Redo preserves this name"   Loc: [...ControlVcaCommandsTest.cpp(608)]

# restore, rebuild, rerun
git apply -R .../logs/reintroduce-bug.patch                        # EXIT=0
git diff --exit-code -- src/core/ControlCommandsVca.cpp            # EXIT=0  (product file identical to HEAD)
cmake --build build --target zene ControlVcaCommandsTest -j4        # EXIT=0  (build-3-restored.log)
cd build/tests && ctest -R '^ControlVcaCommandsTest$' --output-on-failure
                                                                   # EXIT=0  (test-4-green-restored.log)

# the vca command family, built then run
cmake --build build --target VcaGroupTest VcaRefreshAtomicityTest ControlVcaEditGroupsTest \
      ControlVcaNestTest ControlVcaLockedEditsTest MixerToolsTest -j4
                                                                   # EXIT=0  (build-4-family.log)
cd build/tests && ctest -R '^(VcaGroupTest|VcaRefreshAtomicityTest|ControlVcaCommandsTest|ControlVcaEditGroupsTest|ControlVcaNestTest|ControlVcaLockedEditsTest|MixerToolsTest)$' --output-on-failure
                                                                   # EXIT=0  (test-6-family-built.log, 7/7 Passed)
```

Gates, one command at a time (the prescribed one-command gate could not run —
see Self-check, item 6):

```sh
bash tests/fork-sources-gate.sh              # EXIT=0 (gate-fork-sources.log)
bash tests/all-sources-reproduce.sh          # EXIT=0 (gate-all-sources-reproduce.log)
bash tests/no-upstream-regression-gate.sh    # EXIT=0 (gate-no-upstream-regression.log)
tests/scripted/check-namespace               # EXIT=0 (gate-check-namespace.log)
bash tests/no-tautology-gate.sh              # EXIT=0 (gate-no-tautology.log)
python3 tests/doc-figures-gate.py            # EXIT=0 (gate-doc-figures.log)
bash tests/complexity-gate.sh --check        # EXIT=2 without lizard; EXIT=0 with
                                             # PATH=<log folder>/venv/bin (gate-complexity.log):
                                             # "PASS (check mode: no regressions; baseline not written)"
bash tests/file-length-gate.sh --check       # EXIT=0 (gate-file-length.log):
                                             # "PASS (check mode: no regressions; baseline not written)"
python3 .../qwen/feature_check.py <worktree> # EXIT=1, script cannot build its base cache
                                             # (gates-1.log) — environment, detailed in Self-check
python3 .../qwen/submit_check.py <worktree> 4908
                                             # EXIT=1 (submit-1.log): PASS commits, PASS clean tree,
                                             # PASS report, PASS tests/claim-only, FAIL gates
```

The branch changes no source file, so neither ratchet can report a new item in
"my files"; both were run anyway and both list zero `REGRESSION:` lines.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with
   it.** Not applicable in the literal sense — the verdict is ALREADY-FIXED and
   this session changed no product code. The equivalent was done: the pre-fix
   lambda was put back (`reintroduce-bug.patch`, a 2-line working-tree edit),
   rebuilt (`build-2-red.log` EXIT=0) and run → `ctest` EXIT=8 with
   `Actual: "VCA 0"`, `Expected: "Redo preserves this name"` at
   `ControlVcaCommandsTest.cpp:608` (test-3-red.log). Then `git apply -R`
   EXIT=0, `git diff --exit-code` EXIT=0, rebuild EXIT=0, `ctest` EXIT=0
   (test-4-green-restored.log). Same binary, same test, opposite results.

2. **The test is deterministic.** It uses no timing, sleeps, threads or random
   values: `createGroup(name)` → `vca.create`, `control.undo`, `control.redo`,
   `vca.get_state`, each invoked synchronously through `ControlRegistry` with
   `ControlRegistry::setReady(true)` in `initTestCase`; the only clock in the
   run is QtTest's duration report. Undo/redo depth is driven by the
   `ProjectJournal`, and the assertion is on the returned `name` string.

3. **The fix is at the cause and complete.** The cause is the redo closure's
   missing `name` capture; it now captures `name`
   (`ControlCommandsVca.cpp:158,160`). All four `createVcaGroup` sites in
   `src/` were checked (table above): the command itself, the redo, the
   `vca.remove` restore (`snap.name`), and the definition's empty-name default.
   `vca.rename`, the other writer of a name, already captures both directions.

4. **No collateral damage.** The fix changes one capture list and one argument;
   the saved form (`<vcagroup name=...>`, `Mixer.cpp:3135-3137`) is untouched,
   so old projects load as before and a named group still round-trips. No limit
   or check was added or changed anywhere, so no other caller is affected;
   `file-length` and `complexity` show no new item and 7/7 vca-family tests pass.

5. **ALREADY-FIXED evidence.** `src/core/ControlCommandsVca.cpp:160` passes the
   captured `name` to `createVcaGroup`, introduced by
   `e0ae11ff28a899bf4fc1f08952d6126b4f78f32d` (ancestor of HEAD), with the
   regression at `tests/src/core/ControlVcaCommandsTest.cpp:591` and the
   commit's own RED/GREEN transcripts under
   `docs/luna-easy-fixes-2026-10-06/cluster-4908-{red,green}.md`.

6. **Gates: eight of eight pass individually; the one-command gate cannot run in
   this lane.** `feature_check.py` computes a base-commit listing by running
   `git -C .../gate-baselines/tree checkout -q --detach <base>`, which the lane
   guard refuses (exit 97, "bunny-guard: 'git -C ... checkout -q --detach ...'
   is not allowed in a Bunny lane"), and the cache it would write is on a
   read-only mount (`OSError: [Errno 30] Read-only file system: .../gate-baselines/
   23cd3568...-complexity.log`; `findmnt` shows the whole
   `~/.local/share/zene-bunny-fix` as `ro`). That base commit is HEAD here, with
   a clean tree, so the same eight gates were run directly in the worktree; all
   eight pass (exit codes above). `lizard` is not installed for this session, so
   the complexity gate was measured with a scratch venv under the log folder —
   no gate script, limit or baseline was edited. This row needs the queue to
   seed the base cache (or the submission run outside the lane jail).

   `submit_check.py` therefore reports exactly one FAIL, this row, and no other
   (submit-1.log, exit 1):

   ```text
   PRE-SUBMIT CHECK for 4908
     PASS  commits on the branch
     PASS  working tree clean
     PASS  report docs/qwen-fixes-2026-10/cluster-4908.md
     PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
     FAIL  gates (feature_check.py)
   ```

   There is no fix available from inside a lane: seeding requires a writable
   `qwen/gate-baselines/` and an allowed `git checkout --detach`, and writing
   the JSON by hand would be fabricating gate data. The queue action is to
   pre-compute `gate-baselines/23cd3568d9a36b46186ada831ed4f536e29749f2.json`
   (or run the gate outside the jail).

## Other findings

- The build tree had never built `VcaGroupTest`, `VcaRefreshAtomicityTest`,
  `ControlVcaEditGroupsTest`, `ControlVcaNestTest`, `ControlVcaLockedEditsTest`,
  `MixerToolsTest` or the GUI `VcaStripViewTest` / `VcaStripLifetimeTest`; a
  `ctest -R 'Vca|MixerTools'` before building them reported them as `Not Run`
  (test-5-family.log, exit 8). I built the six non-GUI ones and they pass; the
  two GUI targets were left alone because this fix touches no GUI code.
- `tests/src/core/ControlVcaCommandsTest.cpp` is 892 physical lines but within
  the 500 *code*-line gate, so the file-length ratchet is not complaining.
