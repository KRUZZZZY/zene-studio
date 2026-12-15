FALSE-POSITIVE

new-p21-102: `src/core/ControlRegistryRecords.cpp:72` — `flushNestedRecords` looks the wrapper up with
`m_commands.value(wrapperId)`. The state the finding describes, a stale or removed wrapper id, cannot occur in
any build, and the fallback the line takes ("does not coalesce") is the conservative behaviour the contract
wants. No product change.

## Evidence

**1. The line is as described, and the lookup cannot mutate the registry.**
`src/core/ControlRegistryRecords.cpp:72` reads `const QString joined = m_commands.value(wrapperId).coalescesWrapped;`,
and `:73` joins a coalescing run only when `!joined.isEmpty()`. `m_commands` is a `QHash<QString, ControlCommand>`
(`include/ControlRegistry.h:405`). Qt 6 `QHash::value` is `const` and `noexcept` and returns "a default-constructed
value if this parameter has not been supplied" for a missing key (`qhash.html`, read through the Qt documentation
tool this session). So the default construction is the returned copy: no insert, no resize, no state change.

**2. The wrapper id at that call is always registered.**
`flushNestedRecords` has exactly one call site: `src/core/ControlRegistry.cpp:597`, inside `recordCall`, whose only
call site is `:566` inside `runHandler`, whose only call site is `:287` inside `dispatch`. `dispatch` resolves the id
at `:242`, returns the typed `ControlErrorKind::NotFound` at `:243-247` when it is absent, and forwards `cmd->id` at
`:273` — the key it was registered under. A command cannot reach `runHandler`, and therefore cannot reach
`flushNestedRecords`, unless `dispatch` found it in `m_commands`.

**3. A registered id never becomes unknown.**
`registerCommand` refuses an empty or duplicate id with `qFatal` and otherwise only inserts
(`src/core/ControlRegistry.cpp:147-155`); `command()` returns null for a missing id instead of erasing (`:169-173`).
No `m_commands` erase, remove, clear or reassignment exists in the tree: every `m_commands` use is listed in
`logs/006-search-evidence.md`, and `m_commands.remove` and `unregisterCommand` both return 0 matches. The constructor
is private (`include/ControlRegistry.h:316-317`, no `friend`), and `instance()` builds the singleton and registers the
whole command set in the same step (`src/core/ControlRegistry.cpp:134-141`), so no registry exists without its
commands. `destroy()` has no production caller (definition `:138`; the only callers are tests).

**4. Even if the lookup missed, "does not coalesce" is the right answer, and there is nothing left to fail.**
`flushNestedRecords` runs after the handler returned its result and after the journal step exists; its contract is to
write the held records (`include/ControlRegistry.h:353-355`). With no wrapper declaration, one held call is recorded
as itself (`src/core/ControlRegistryRecords.cpp:82-84`) and several become the wrapper's aggregate (`:87`), so no undo
entry is lost and the record is the child's own — the same record a call outside a wrapper gets. The function returns
`void` and its caller has already computed the reply, so a "typed failure" would have no receiver and would have to
drop the held records, losing undo steps. The finding's suggested fix cannot be implemented honestly at this seam.

**5. The same missing-command convention is used in the same tail.**
`src/core/ControlRegistry.cpp:567` reads `m_commands.value(commandId).resultSchema` for `control::finishResult`, and
`finishResult` accepts an empty schema (`src/core/ControlSchema.cpp:191-193` returns no violation for an empty
schema). `mayCoalesce` (`src/core/ControlRegistryRecords.cpp:35-39`) likewise treats a missing command as "no
declaration". A missing command at bookkeeping time is a benign default throughout, not a failure.

**6. The guard is live and covered by existing tests.**
`tests/src/core/ControlRegistryTest.cpp:176` `unknownCommandIsNotFound` asserts that an unregistered id returns
`not_found`; `tests/src/core/ControlRegistryNestingTest.cpp:431` and `:493` cover the wrapper path (the wrapper is
registered at `:510` before it is invoked). All five `ControlRegistry*` tests passed in this build:
`logs/005-ctest-controlregistry.log`, EXIT=0, 5/5.

## Why there is no regression test

A regression test needs a registered command to become unregistered between `dispatch` and the record tail. The API
offers no way: there is no removal call, the constructor is private, there is no `friend` or test seam
(`include/ControlRegistry.h:316-317`; a grep for `friend class` in that header returns 0), and `destroy()`/`instance()` gives a fresh
instance whose own `m_nestedRecords` is empty, so held records never outlive the registry that holds them. A test that
called the private function directly would need a production seam added for a state that cannot occur.
`cluster-new-p21-67.md` in this folder reached the same conclusion for a NULL branch that cannot be taken.

## Commands and results

`<logs>` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-102.r1/logs`
`<wt>` = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-102`

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 001 | `cd <wt> && FEATURE_CHECK_LOG_DIR=<logs>/gates-before python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt> > <logs>/001-feature-check-before.log 2>&1; echo EXIT=$? >> <logs>/001-feature-check-before.log` | 0 | `001-feature-check-before.log`: all eight rows PASS, RESULT: PASS |
| 002 | `cd <wt> && cmake --build build --target ControlRegistryTest ControlRegistryNestingTest -j4 > <logs>/002-build-tests.log 2>&1; echo EXIT=$? >> <logs>/002-build-tests.log` | 0 | `002-build-tests.log` |
| 003 | `cd <wt>/build/tests && ctest -R 'ControlRegistry' --output-on-failure > <logs>/003-ctest-controlregistry.log 2>&1; echo EXIT=$? >> <logs>/003-ctest-controlregistry.log` | 8 | `003-ctest-controlregistry.log`: `ControlRegistryTest` and `ControlRegistryNestingTest` Passed; three siblings **Not Run** because their executables were not built yet (not failures) |
| 004 | `cd <wt> && cmake --build build --target ControlRegistryDisplayTest ControlRegistryFailedEditTest ControlRegistryObserverTest -j4 > <logs>/004-build-tests-2.log 2>&1; echo EXIT=$? >> <logs>/004-build-tests-2.log` | 0 | `004-build-tests-2.log` |
| 005 | `cd <wt>/build/tests && ctest -R 'ControlRegistry' --output-on-failure > <logs>/005-ctest-controlregistry.log 2>&1; echo EXIT=$? >> <logs>/005-ctest-controlregistry.log` | 0 | `005-ctest-controlregistry.log`: 5/5 Passed |
| 006 | fff `grep`/`multi_grep` queries (`flushNestedRecords`, `runHandler(`, `m_commands`, `m_commands.remove`, `unregisterCommand`, `ControlRegistry::destroy`, `friend`) plus the Qt `QHash::value` page | n/a | `006-search-evidence.md` (transcribed tool output) |
| 007 | `L=<logs>; cd <wt> && BASE=$(git merge-base HEAD 050/m0-train-62) && { echo "base=$BASE"; echo "HEAD=$(git rev-parse HEAD)"; echo "changed files vs base:"; git diff --name-only "$BASE"..HEAD; echo "count=$(git diff --name-only "$BASE"..HEAD \| wc -l)"; echo "status --porcelain:"; git status --porcelain; } > $L/007-changed-vs-base.txt 2>&1; cat $L/007-changed-vs-base.txt; echo "EXIT=$?"` | 0 | `007-changed-vs-base.txt`: base = HEAD = `8e48d6bd35c7c62202d5d0f880e43926500f4e15`, 0 changed files, clean status |
| 008 | `cd <wt> && git add docs/qwen-fixes-2026-10/cluster-new-p21-102.md && git commit -m ... > <logs>/008-commit.log 2>&1; echo "EXIT=$?" >> <logs>/008-commit.log` | 0 | `008-commit.log`: `1 file changed, 113 insertions(+)` |
| 009 | `cd <wt> && python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <wt> new-p21-102 > <logs>/009-submit-check.log 2>&1; echo EXIT=$? >> <logs>/009-submit-check.log` | 0 | `009-submit-check.log`: five mechanical rows PASS, five ASK items, `RESULT: PASS - submit` |
| 010 | `cd <wt> && git add docs/qwen-fixes-2026-10/cluster-new-p21-102.md && git commit -m ... > <logs>/010-commit-2.log 2>&1; echo "EXIT=$?" >> <logs>/010-commit-2.log` | 0 | `010-commit-2.log`: `1 file changed, 6 insertions(+)` |
| 011 | the same `submit_check.py` command, re-run after the report amendment, into `<logs>/011-submit-check-final.log` | 0 | `011-submit-check-final.log`: five mechanical rows PASS, `RESULT: PASS - submit` |

**Not run:** steps 3-4b (RED/GREEN and the reverse-patch proof). They need a product change to revert, and this
verdict makes none. No `zene` rebuild was needed for the same reason; the two build commands above only built test
executables that had never been built in this build tree.

## Self-check

`submit_check.py` for `new-p21-102` passes every mechanical row (`logs/009-submit-check.log`, EXIT=0:
commits on the branch, clean tree, report, claim-only-closure test rule, gates). Its five ASK items are answered
below.

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Not applicable:
  the verdict is FALSE-POSITIVE and the branch changes no product file (`logs/007-changed-vs-base.txt`: 0 files,
  `git diff --name-only` empty). There is no product hunk to reverse. Why no test *can* exist is argued under "Why
  there is no regression test": the state needs a registry that loses a registered command, and the API has no
  removal, no public constructor and no test seam (`include/ControlRegistry.h:316-317`;
  `src/core/ControlRegistry.cpp:147-155`, `:169-173`).
- **The test is deterministic.** Not applicable, no test was written. The evidence is code the compiler sees plus two
  existing deterministic tests that were run (`logs/005-ctest-controlregistry.log`, EXIT=0).
- **The fix is at the cause and complete; every caller and sibling checked.** No fix. Callers and siblings of the
  cited line were walked and stay consistent: the single call chain `dispatch` -> `runHandler` -> `recordCall` ->
  `flushNestedRecords` (`src/core/ControlRegistry.cpp:242-247`, `:273`, `:287`, `:566`, `:597`), and the sibling
  missing-command lookups `mayCoalesce` (`src/core/ControlRegistryRecords.cpp:35-39`) and the `resultSchema` lookup
  (`src/core/ControlRegistry.cpp:567`, `src/core/ControlSchema.cpp:191-193`). All use a benign default, and none can
  observe an absent command.
- **No collateral damage.** Nothing in product code changed, so project load, saved data and every limit are exactly
  as before. The gates pass on the tree (`logs/001-feature-check-before.log`, EXIT=0) and the five `ControlRegistry*`
  tests pass (`logs/005-ctest-controlregistry.log`, EXIT=0).
- **ALREADY-FIXED / FALSE-POSITIVE needs the code or the intended contract.** Given above: the guard that makes the
  state unreachable (`src/core/ControlRegistry.cpp:242-247` with `:273`), the absence of any removal
  (`:147-155`, `:169-173`, 0 matches for `m_commands.remove`/`unregisterCommand`), and the contract that the fallback
  already satisfies (`include/ControlRegistry.h:353-355`, `src/core/ControlRegistryRecords.cpp:82-87`).

## Other findings

- Three of the five `ControlRegistry*` test executables were not built in this build tree when the session started
  (`logs/003-ctest-controlregistry.log` shows them "Not Run"). Building them (`logs/004-build-tests-2.log`, EXIT=0)
  makes the family pass. No product defect.
- Observation only, not claimed as a defect and not changed here: `runHandler` reaches `recordCall`
  (`src/core/ControlRegistry.cpp:566`) after several journal calls. If one of those threw, the outer catch in
  `dispatch` would skip `recordCall` and the held nested records would be written by the next top-level non-mutating
  command under that command's name. I found no evidence that those calls throw, so this is not a claim.
