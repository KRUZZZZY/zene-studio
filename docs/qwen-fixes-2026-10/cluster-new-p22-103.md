FALSE-POSITIVE

new-p22-103: FALSE-POSITIVE

## The claim and the code

The finding says `flushNestedRecords` swaps `held` from `m_nestedRecords` and, when `held` is empty,
falls through to `recordAggregate` with zero children, writing a spurious transaction and provenance
change. The body does read that way (`src/core/ControlRegistryRecords.cpp:64-88`): after the
`held.size() == 1` branch, `recordAggregate(wrapperId, wrapper, step, held, nestedIds)` runs
(`:87`), and with an empty vector it would record `commands = 0`, `inverse.children = []`, a class of
`aggregateClassOf({})` = empty (`:41-58`), and a `provenance::recordChange` (`ControlRegistryRecords.cpp:156`).

It cannot be reached with an empty vector. The only caller refuses the empty case:

- `src/core/ControlRegistry.cpp:597` - `if (!mutating && m_wrapperDepth == 0 && !m_nestedRecords.isEmpty()) { flushNestedRecords(commandId, *result, step); }`. `held` is a swap of `m_nestedRecords` (`ControlRegistryRecords.cpp:66-67`), so it is empty exactly when `m_nestedRecords` is, and the call is not made then.
- `include/ControlRegistry.h:352-355` - `m_nestedRecords` and `flushNestedRecords` are private; the call at `ControlRegistry.cpp:597` is the only one. `recordCall` (`ControlRegistry.cpp:574-598`) is the only writer, and it appends only in a wrapper frame and only for a call that records its own step (`:585-590`); `recordsItsOwnStep` (`:379-382`) is false for a non-mutating call, so a wrapper that runs no mutating child appends nothing.
- The guard is not a later repair: `git log -S'!m_nestedRecords.isEmpty()' -- src/core/ControlRegistry.cpp` returns `46e1c56e2d`, the commit that introduced `flushNestedRecords`; `git show 46e1c56e2d -- src/core/ControlRegistry.cpp` adds the function and the guarded call in one hunk. No revision of this branch ever had the unguarded call.

Adding the suggested early return inside `flushNestedRecords` would be unreachable code with no test
able to distinguish it (procedure step 4b could not be satisfied), so this report claims the code
path, not a rewrite. The regression test below locks the behaviour and shows the guard is what
prevents the defect: with the guard temporarily removed, the test fails; on the branch, it passes.

## The test

`tests/src/core/ControlRegistryNestingTest.cpp`, slot `aWrapperWithNoMutatingChildRecordsNothing`
(added; the file already registered in `tests/fork-sources.txt`). It registers `test.empty_wrap`, a
non-mutating wrapper whose handler invokes only `test.empty_wrap_read`, a non-mutating child, then
asserts the registry recorded no transaction, the provenance section gained no change, and the
journal undo depth did not move.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-103.r1/logs`.

| Step | Command | Exit |
| --- | --- | --- |
| baseline build | `cmake --build build --target ControlRegistryNestingTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?` | EXIT=0 |
| baseline test (branch, before the new slot) | `cd build/tests && ctest -R ControlRegistryNestingTest --output-on-failure > logs/test-1.log 2>&1; echo EXIT=$?` | EXIT=0 |
| build with the new slot | `cmake --build build --target ControlRegistryNestingTest -j4 > logs/build-2.log 2>&1; echo EXIT=$?` | EXIT=0 |
| GREEN on the branch | `cd build/tests && ctest -R ControlRegistryNestingTest --output-on-failure > logs/test-2.log 2>&1; echo EXIT=$?` | EXIT=0 |
| RED preparation: drop the caller guard (not committed) | `git diff -- src/core/ControlRegistry.cpp > logs/guard-removed.patch; echo $?` | 0 (patch in `logs/guard-removed.patch`) |
| RED build | `cmake --build build --target ControlRegistryNestingTest -j4 > logs/build-3.log 2>&1; echo EXIT=$?` | EXIT=0 |
| RED, full family | `cd build/tests && ctest -R ControlRegistryNestingTest --output-on-failure > logs/test-3.log 2>&1; echo EXIT=$?` | EXIT=8 |
| RED, the slot alone | `cd build/tests && ./ControlRegistryNestingTest aWrapperWithNoMutatingChildRecordsNothing > logs/test-3-single.log 2>&1; echo EXIT=$?` | EXIT=1 |
| restore | `git apply -R logs/guard-removed.patch; echo $?` | 0 |
| GREEN rebuild | `cmake --build build --target ControlRegistryNestingTest -j4 > logs/build-4.log 2>&1; echo EXIT=$?` | EXIT=0 |
| GREEN, full family | `cd build/tests && ctest -R ControlRegistryNestingTest --output-on-failure > logs/test-4.log 2>&1; echo EXIT=$?` | EXIT=0 |
| GREEN, the slot alone | `cd build/tests && ./ControlRegistryNestingTest aWrapperWithNoMutatingChildRecordsNothing > logs/test-4-single.log 2>&1; echo EXIT=$?` | EXIT=0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1; echo EXIT=$?` | EXIT=0, `RESULT: PASS` |

RED output (`logs/test-3-single.log`):
`FAIL!  : ControlRegistryNestingTest::aWrapperWithNoMutatingChildRecordsNothing() 'registry->transactions().isEmpty()' returned FALSE. (a wrapper that ran no mutating child recorded a transaction)` at `ControlRegistryNestingTest.cpp(598)`. The same build also failed `throwingHandlerRestoresDispatchDepth` (2 transactions, 1 expected) and `foldedNestedChangeIsNotClaimedReversible` (2, 1 expected) - the guard protects every top-level non-mutating call, not only the failing one.

After the reverse apply, `git status --short` shows only `M tests/src/core/ControlRegistryNestingTest.cpp`: no product file is part of this commit.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it:** there is no product fix in this commit, so the proof is against the code that prevents the defect. With the caller guard removed (`git apply -R logs/guard-removed.patch` applied to `src/core/ControlRegistry.cpp`, build-3 EXIT=0), the slot fails: `test-3-single.log` EXIT=1 and `test-3.log` EXIT=8. Restored (build-4 EXIT=0), `test-4-single.log` EXIT=0 and `test-4.log` EXIT=0. The guard is the only change between the two runs.
- **Deterministic:** no sleeps, no wall-clock and no threads. The test drives the registry in-process (`ControlRegistry::invoke`), compares counts taken in the same call (`section.size()`, `journal->undoDepth()`, `registry->transactions()`), and injects nothing time-based.
- **Fix at the cause, callers and siblings checked:** there is no defect to fix in the current code. The one caller of `flushNestedRecords` (`ControlRegistry.cpp:597`) guards the empty vector; `recordCall` (`:574-598`) is its only writer and only appends for a call inside a wrapper that records its own step (`:585-590`); the declaration is private (`include/ControlRegistry.h:352-355`). Siblings in the same file were read: `extendForMergedStep` (`ControlRegistryRecords.cpp:90`) and `recordAggregate` (`:121`), both reached only from `flushNestedRecords` after its `size() == 1` / `>= 2` split, so both always see at least one child.
- **No collateral damage:** no product file changed, so loaded projects, saves and the journal behave exactly as on the branch tip. The test-only change adds one slot to an existing fork test file (already registered), with no limit or check added anywhere.
- **Not-real evidence:** the code citations are above - `ControlRegistry.cpp:379-382` (`recordsItsOwnStep`), `:585-590` (append only in a wrapper frame), `:597` (the guarded call), `include/ControlRegistry.h:352-355` (private), `ControlRegistryRecords.cpp:64-88` (the flush body) and `:121` (`recordAggregate`); the history evidence is `git log -S'!m_nestedRecords.isEmpty()' -- src/core/ControlRegistry.cpp` -> `46e1c56e2d`.
- **Realtime, undo, commands:** no product code changed, so nothing new runs on the audio thread, undo gains no step (the test asserts the undo depth does not move), and no control command is added or changed.
- **Registration:** no new product or test file; `tests/fork-sources.txt` and `tests/upstream-modifications.txt` are unchanged, and the fork-sources gate passes.
- **Gates:** `logs/gates-1.log` - fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures all `exit 0`; complexity and file-length `no new item in your files`; `RESULT: PASS`, EXIT=0.

## Other findings

- A wider probe (`ctest -R 'ControlRegistry|Undo|Reversib|Provenance'`, `logs/test-5.log` EXIT=8) mostly reports "Not Run" because those test binaries are not built in this lane's build tree, and two that are built fail for a missing plugin, not for anything in this diff: `ControlUndoStructuralTranscript` (`logs/test-6.log`: `plugin.load returned no instance id`, `10 device(s) in this build, 7 loadable`) and `ControlReversibilityTranscript` (`AssertionError: ... the LADSPA host plugin 'ladspaeffect' is not in this build`, `test-6.log` EXIT=8). They run `build/zene` over the control socket and need plugin fixtures this build does not have.
