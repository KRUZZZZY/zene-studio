FALSE-POSITIVE

# Cluster new-p20-39 — "The custom-access test may call an undeclared function"

## The finding

`tests/src/core/CustomAccessTest.cpp:279` (historical line) was reported to call `markWhatsNewSeen()`
with "no declaration in the shown translation unit or its direct includes", so the test target would
fail to compile. The finding itself is conditional ("If no included header declares it") and carries
`confidence: low`.

## Decision: FALSE-POSITIVE

The call has a declaration in scope, from a direct include of the same translation unit, and the
target compiles, links and passes on this branch.

### Evidence (all read in this session)

The call site has moved. The fixture body was split out of `CustomAccessTest.cpp` into an included
part file by commit `76bb7be2b1`, so the call is now:

- `tests/src/core/CustomAccessTestParts1.h:160` — `markWhatsNewSeen();`, inside
  `CustomAccessTest::theReleaseNotesAreShownOncePerVersion()` (declared at
  `tests/src/core/CustomAccessTest.cpp:145`).

Its declaration, in the same translation unit via a direct include:

- `tests/src/core/CustomAccessTest.cpp:49` — `#include "ControlRegistryGroups.h"`.
- `tests/src/core/CustomAccessTest.cpp:202` — `#include "CustomAccessTestParts1.h"`, i.e. the call is
  compiled *after* the header that declares it.
- `tests/src/core/CustomAccessTest.cpp:62` — `using namespace lmms;`, so the unqualified call resolves
  to the `lmms` declaration.
- `include/ControlRegistryGroups.h:961` — `LMMS_EXPORT void markWhatsNewSeen();`, inside
  `namespace lmms` (opened at `include/ControlRegistryGroups.h:33`). The declaration is unguarded:
  there is no `#if`/`#ifdef` between it and the namespace (the `#ifdef LMMS_HAVE_WASM` guard in this
  header covers only the `wasm.*` group further up).
- `include/ControlRegistryGroups.h:958-959` — the intended contract: "`app.ask` / `app.whats_new`
  (`src/core/ControlCommandsAssistant.cpp`), and what `window.whats_new` calls once the notes are on
  screen: this version's notes count as shown."

The definition exists and is unconditionally compiled:

- `src/core/ControlCommandsAssistant.cpp:260` — `void markWhatsNewSeen() { ... }`.
- `src/core/CMakeLists.txt:1242` — `core/ControlCommandsAssistant.cpp` in the core source list, not
  inside a conditional block.

It was never undeclared. `tests/src/core/CustomAccessTest.cpp` and `include/ControlRegistryGroups.h`
both gained the include and the declaration in the *same* commit, `a8190c9b29` ("0.5.0 W3 L13/L14:
offline assistant, what's new, large clock, keep on top, tidy, panel focus"), which is also where the
call was added (`git log -S` on both files returns only `a8190c9b29`):

```
diff --git a/tests/src/core/CustomAccessTest.cpp b/tests/src/core/CustomAccessTest.cpp
@@ -31,7 +32,9 @@
 #include <QJsonArray>
 #include <QTemporaryDir>
 
+#include "ConfigManager.h"
 #include "ControlRegistry.h"
+#include "ControlRegistryGroups.h"
 #include "ControlVocabulary.h"
```

In the last single-file version of the test (`8c7c6cbb44:tests/src/core/CustomAccessTest.cpp`,
503 lines) the direct include is already present at line 48 of that same translation unit, and line
279 there is a `{` inside `aSavedSelectionComesBack`, not a call — the reported line number does not
point at the call in any version of the file.

The build proves the claim is false: the target compiles *and links*, and the case passes. A missing
declaration would stop the compiler; a missing definition would stop the linker; neither happened.

## Test matrix (procedure step 3)

No product code was changed, so there is no RED/GREEN pair to produce. What was checked:

| Path | Result |
| --- | --- |
| Normal path — build the owning target | build EXIT=0, `Built target CustomAccessTest`, `Linking CXX executable CustomAccessTest` |
| Normal path — run the owning test | `1/1 Test #403: CustomAccessTest ... Passed`, ctest EXIT=0 |
| Failure path — undeclared symbol | not reproducible: declaration at `include/ControlRegistryGroups.h:961` is in scope at the call (`tests/src/core/CustomAccessTest.cpp:49` + `:202`) |
| Link path — undefined symbol | not reproducible: definition at `src/core/ControlCommandsAssistant.cpp:260`, compiled unconditionally (`src/core/CMakeLists.txt:1242`) |
| Exhaustion path | not applicable: no loop, allocation or limit is involved in a declaration |
| Reconfiguration path | the file is in the unconditional core source list; the `ZENE_UPDATE_CHECK=OFF` configuration is recorded as `-fsyntax-only` clean for this file in `docs/050-features/Q050-501.md:32-35` |
| Audio-thread constraints | untouched: no `src/` or `include/` file was modified by this job |
| Supported-platform build | untouched: no API was added or changed; the declaration is plain C++ with `LMMS_EXPORT` |

## Commands and exit codes

Run from the worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p20-39`; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-39.r1/logs/`.

1. Locate the owning test (log `ctest-list-1.log`): the binary was not built yet, and ctest -N
   reported `Test #403: CustomAccessTest`.

```
cd build/tests && ctest -N -R CustomAccess > .../logs/ctest-list-1.log 2>&1; echo EXIT=$?
EXIT=0
```

2. Build the target that contains the call (`build-1.log`):

```
cmake --build build --target CustomAccessTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?
[100%] Building CXX object tests/CMakeFiles/CustomAccessTest.dir/src/core/CustomAccessTest.cpp.o
[100%] Linking CXX executable CustomAccessTest
[100%] Built target CustomAccessTest
EXIT=0
```

3. Run the test that holds the call (`test-1.log`):

```
cd build/tests && ctest -R "^CustomAccessTest$" --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?
1/1 Test #403: CustomAccessTest .................   Passed    3.10 sec
100% tests passed out of 1
EXIT=0
```

`theReleaseNotesAreShownOncePerVersion` is one of the cases in that binary, so the call at
`tests/src/core/CustomAccessTestParts1.h:160` was executed, not just compiled.

4. Gates (`gates-1.log`), unpiped exit code:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1; echo EXIT=$?
feature-check kads-new-p20-39 (base 8e48d6bd3, 0 changed files; ...)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

5. Completion check (`submit-1.log`, before the report existed), unpiped exit code:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p20-39 > .../logs/submit-1.log 2>&1; echo EXIT=$?
  FAIL  commits on the branch - nothing committed since the base
  PASS  working tree clean
  FAIL  report docs/qwen-fixes-2026-10/cluster-new-p20-39.md - missing
  FAIL  report has a 'Self-check' section answering every ASK item below
  FAIL  tests added or changed
  PASS  gates (feature_check.py)
RESULT: FAIL - 4 item(s) to fix before submitting
EXIT=1
```

6. Gates re-run with this report as the only changed file (`gates-2.log`), unpiped exit code:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-2.log 2>&1; echo EXIT=$?
feature-check kads-new-p20-39 (base 8e48d6bd3, 1 changed files; ...)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

7. Completion check re-run after the report was committed (`submit-2.log`), unpiped exit code:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p20-39 > .../logs/submit-2.log 2>&1; echo EXIT=$?
PRE-SUBMIT CHECK for new-p20-39
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p20-39.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
RESULT: PASS - submit
EXIT=0
```

No FAIL remains.

## Self-check

Answers to every ASK item from `submit_check.py`, with evidence.

**ASK — "The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
Not applicable, and deliberately so: the verdict is FALSE-POSITIVE and this job changes no product
file, so there is no product change to revert. `git diff --name-only` over this branch's commits
lists only this report. The finding is a compile-time claim, and it is refuted by the compiler
itself: `build-1.log` shows `CustomAccessTest.cpp.o` compiled and the executable linked with
`EXIT=0`, and `test-1.log` shows the binary that contains the call passing with `EXIT=0`. A test
that "fails without the fix" cannot be written here because no revertible change exists; adding one
would be a fabricated fix for behaviour that is already correct.

**ASK — "The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
values it uses)."**
The relevant existing case, `theReleaseNotesAreShownOncePerVersion`
(`tests/src/core/CustomAccessTestParts1.h:154-162`), uses no timing, sleep or race. It is
deterministic by construction: `initTestCase` redirects `HOME` to a `QTemporaryDir` and loads a
throwaway config (`tests/src/core/CustomAccessTestParts1.h:27-36`), so the `ui/whatsnewseen` marker
starts absent; the case asserts `seen == false`, calls `markWhatsNewSeen()`, then asserts
`seen == true`. The version it compares against is `LMMS_VERSION`, a compile-time constant, not a
clock. I changed nothing in it.

**ASK — "The fix is at the cause and complete: every caller and sibling of what you changed was
checked and stays consistent."**
No fix was made, so nothing was changed. The call graph of `markWhatsNewSeen()` was still walked to
confirm the declaration is not a stale leftover: two callers exist — the test
(`tests/src/core/CustomAccessTestParts1.h:160`) and the GUI path
(`src/gui/ControlCommandsWorkspace.cpp:198`, inside `window.whats_new`, exactly the contract the
header comment at `include/ControlRegistryGroups.h:958-959` describes). Both see the same single
declaration at `include/ControlRegistryGroups.h:961` and the same definition at
`src/core/ControlCommandsAssistant.cpp:260`. There is no second declaration, no overload and no
`#ifdef` variant to keep in step.

**ASK — "No collateral damage: old projects and saved data still load as before, and any limit or
check you added does not hit other callers that legitimately exceed it."**
No product file, save format, limit or check was touched; the only added file is this report.
`git status --porcelain` is empty at submission. Behaviour is bit-for-bit what the branch already
shipped.

**ASK — "If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
contract that shows it."**
Given above under "Evidence": `tests/src/core/CustomAccessTest.cpp:49` (direct include) and `:202`
(the part file, included after it), `include/ControlRegistryGroups.h:961` (the declaration, inside
`namespace lmms`, unguarded), `tests/src/core/CustomAccessTest.cpp:62` (`using namespace lmms;` so
the unqualified call resolves), `src/core/ControlCommandsAssistant.cpp:260` (the definition),
`src/core/CMakeLists.txt:1242` (compiled unconditionally). The intended contract is the header
comment at `include/ControlRegistryGroups.h:958-959`: `markWhatsNewSeen()` is the supported way to
mark this version's notes as shown once they are on screen. That is precisely what the test does.
Confirmed empirically by `build-1.log` (`EXIT=0`, target built and linked) and `test-1.log`
(`EXIT=0`, case passed).

## Other findings

None. Nothing unrelated was fixed, and no existing test, gate or ratchet was modified.
