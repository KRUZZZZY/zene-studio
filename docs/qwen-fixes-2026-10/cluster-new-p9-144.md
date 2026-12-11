FIXED

# cluster new-p9-144: ExprSynth double-deletes aliased expression pointers

## Verdict evidence

REAL, reproduced and fixed. Before the fix the constructor unconditionally
called `init_expression_step2(m_exprO1)` and `init_expression_step2(m_exprO2)`
and the destructor unconditionally deleted both pointers, so passing the same
`ExprFront*` for both outputs double-initialised and double-deleted it.

Fix (only `plugins/Xpressive/ExprSynth.cpp`, no header/API change):

- `plugins/Xpressive/ExprSynth.cpp:772-776`: keep `m_exprO1 == m_exprO2` when
  aliased, but call `init_expression_step2(m_exprO2)` only when
  `m_exprO2 != m_exprO1`, preventing double-init (no nulling of `m_exprO2`).
- `plugins/Xpressive/ExprSynth.cpp:780-790`: destructor deletes `m_exprO1`,
  then deletes `m_exprO2` only if non-null and `m_exprO2 != m_exprO1`.
- `renderOutput` is unchanged, so aliased rendering behaves as before minus
  the crash.
- Caller check: `plugins/Xpressive/Xpressive.cpp:293-294` creates distinct
  fronts (`makeExprFront` per output) and `:313` passes them to `ExprSynth`;
  no caller change needed and distinct-front behaviour is unchanged.

Registration: `tests/upstream-modifications.txt` gained one entry each for
`plugins/Xpressive/ExprSynth.cpp` and `tests/src/plugins/ExprSynthTest.cpp`
(the existing test file, no new file).

## Regression test

`tests/src/plugins/ExprSynthTest.cpp`, new slot
`aliasedExprFrontIsDeletedOnce`: constructs `ExprSynth` with the same
`new ExprFront("1", 8)` for both outputs, calls `renderOutput(64, output)`,
checks the rendered value, then lets the synth leave scope so the destructor
runs. No timing, sleeps or races.

## Commands and EXIT codes (this session)

Build/test logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-144.r2/logs/`.

- RED build: `cmake --build build -j4 --target ExprSynthTest > .../logs/build-02-red.log 2>&1; echo EXIT=$?` -> EXIT=0
- RED test (before fix): `ctest -R ExprSynthTest --output-on-failure > .../logs/test-02-red.log 2>&1; echo EXIT=$?`
  (run from `build/tests`) -> CTest reported `ExprSynthTest ... ***Exception: SegFault`;
  the log shows `Received signal 11 (SIGSEGV)` in
  `lmms::ExprFrontData` destructor inside `aliasedExprFrontIsDeletedOnce`.
- GREEN build: `cmake --build build -j4 --target ExprSynthTest > .../logs/build-03-green.log 2>&1; echo EXIT=$?` -> EXIT=0
- GREEN test: `ctest -R ExprSynthTest --output-on-failure > .../logs/test-03-green.log 2>&1; echo EXIT=$?`
  (run from `build/tests`) -> EXIT=0 (`100% tests passed out of 1`).
- Step 4b reverse: `git diff -- plugins/Xpressive/ExprSynth.cpp > .../logs/fix.patch` -> EXIT=0;
  `git apply -R .../logs/fix.patch` -> EXIT=0;
  rebuild `cmake --build build -j4 --target ExprSynthTest > .../logs/build-04-red-rebuild.log 2>&1; echo EXIT=$?` -> EXIT=0;
  `ctest -R ExprSynthTest --output-on-failure > .../logs/test-04-red.log 2>&1; echo EXIT=$?` -> EXIT=8 (RED without fix).
- Step 4b re-apply: `git apply .../logs/fix.patch` -> EXIT=0;
  rebuild `cmake --build build -j4 --target ExprSynthTest > .../logs/build-05-green-rebuild.log 2>&1; echo EXIT=$?` -> EXIT=0;
  `ctest -R ExprSynthTest --output-on-failure > .../logs/test-05-green.log 2>&1; echo EXIT=$?` -> EXIT=0 (GREEN with fix).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-144 > .../logs/feature-06.log 2>&1; echo EXIT=$?`
  -> EXIT=0, `RESULT: PASS` (fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures,
  complexity and file-length all PASS).
- Completion check: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-144 new-p9-144`
  -> see Self-check below for its final result and exit code.

## Self-check

Answers to the submit_check ASK items, with evidence:

1. RED/GREEN exit codes: after `git apply -R fix.patch` and rebuild, the test
   crashed with SIGSEGV in the `ExprFrontData` destructor and ctest exited 8
   (`logs/test-04-red.log`); after re-applying `fix.patch` and rebuilding,
   ctest exited 0 (`logs/test-05-green.log`). The first RED run before the fix
   also segfaulted (`logs/test-02-red.log`).
2. Deterministic test: `aliasedExprFrontIsDeletedOnce` uses the constant
   expression `"1"`, zero pans and a fixed 64-frame render. It constructs the
   synth directly with the same `ExprFront*` for both outputs (the test seam)
   and lets it leave scope; there is no wall-clock timing, sleep, thread or
   race.
3. Fix at the cause, callers/siblings checked: constructor
   `plugins/Xpressive/ExprSynth.cpp:772-776` and destructor
   `plugins/Xpressive/ExprSynth.cpp:780-790` are the only ownership sites for
   `m_exprO1`/`m_exprO2`. The only production caller,
   `plugins/Xpressive/Xpressive.cpp:293-294,313`, passes distinct fronts, so
   its behaviour is unchanged; `renderOutput` is unchanged.
4. No collateral damage: no limit or new check was added, no save/load format
   or project data is touched, and distinct-front rendering takes exactly the
   previous path (initialise both, delete both). Old projects load as before.
5. ALREADY-FIXED/FALSE-POSITIVE item: not applicable; the verdict is FIXED
   and the bug was reproduced before the fix (see item 1).

- Tester-skip check: the new slot uses only `QVERIFY`/`QCOMPARE`; no
  `QSKIP`, `QEXPECT_FAIL` or other skip was added.
- Realtime check: constructor/destructor only; `renderOutput` unchanged, so
  nothing new allocates, frees, locks, waits or logs on the audio thread.
- Collateral: distinct fronts (the only production caller,
  `plugins/Xpressive/Xpressive.cpp:293-313`) take the same path as before;
  saved data and project loading are untouched.
- Registration: both modified inherited files are listed in
  `tests/upstream-modifications.txt`; the test target `ExprSynthTest`
  already existed, so no `fork-sources.txt`/`all-sources.txt` CMake change
  was needed, and `feature_check.py` reported PASS for fork-sources and
  all-sources-reproduce.
- Final completion check: `python3 .../submit_check.py <worktree> new-p9-144`
  reported `RESULT: PASS - submit` with EXIT=0 (log `submit-07.log`); it was
  re-run after this Self-check was completed and again reported PASS.

## Other findings

- None.
