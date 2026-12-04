FIXED

# cluster new-p17-248: initial CLAP effect preparation failures were hidden

new-p17-248: FIXED

## Decision: REAL

- `plugins/ClapEffect/ClapEffect.cpp:103-107` (before the fix): the constructor called
  `m_plugin.prepare(engine->outputSampleRate(), engine->framesPerPeriod(), &error)` and dropped both the
  bool result and `error`. `reprepare()` only logged a failure with `qWarning`.
- `plugins/ClapEffect/ClapEffect.h:54`: `unavailableReason()` is empty whenever `m_plugin.isLoaded()`.
  So a plug-in that loads but refuses `clap_plugin.activate()` (`ClapHostLifecycle.cpp:100` sets
  `"clap_plugin.activate() failed"`) had no status anywhere. `processImpl` passes the dry signal through
  (`ClapEffect.cpp`, `if (!m_plugin.isPrepared())`), and the effect looked like a working one.
- Reproduced by the regression test before the fix (RED run below): the plug-in loaded, `isPrepared()` was
  false, and the effect exposed no error.

## Fix (at the cause)

- `ClapEffect.h` / `ClapEffect.cpp`: added `QString m_prepareError`, the accessor `prepareError()`
  (GUI thread only), and the private helper `prepareForEngine()`. The constructor and `reprepare()` both
  go through the helper. It records `"no audio engine"` when there is no engine, the prepare error text on
  failure (a fallback text if the plug-in gave none), and clears the error on success. `reprepare()` keeps
  its `requestChangeInModel` / `doneChangeInModel` bracket and its layout re-apply. The constructor now
  logs a failed initial prepare, as `reprepare()` already logged a failed re-prepare.
- `ClapEffectControls.h` / `.cpp`: `prepareError()` forwards to the effect. The new signal
  `prepareStatusChanged()` is emitted from `poll()` (through the helper `announcePrepareStatus()`, which
  leaves `poll`'s complexity unchanged) only when the error text differs from the last one announced.
  Repeated failed re-prepares, retried on every poll while the plug-in stays unprepared, therefore do not
  re-emit.
- `ClapEffectControlDialog.cpp`: added a word-wrapped `QLabel` with objectName `clapPrepareStatus` under
  the knob grid. Its text is "The plug-in cannot process audio: <error>". It is hidden while the error is
  empty, refreshed on `prepareStatusChanged`, and the dialog re-fits after each refresh.
- Unchanged, as the design requires: `unavailableReason()`, `EffectChain`, MissingDevices and
  `ClapInstrument`. The effect stays "available", so `EffectChain::saveSettings`
  (`src/core/EffectChain.cpp:168-173`) keeps writing its live clap state instead of the preserved-XML
  placeholder. Old projects load exactly as before: nothing in load/save changed.
- Realtime: `m_prepareError` is written in the constructor and in `reprepare()` (GUI thread) and read on
  the GUI thread only. `processImpl` does not touch it, and nothing new runs on the audio thread.
- No control commands were added.

## Regression test

- `tests/src/plugins/ClapEffectPrepareErrorTest.h`: `ClapEffectIntegrationTest::testARefusedActivationIsReportedInTheEffectsStatus`.
  It is a companion of `tests/src/plugins/ClapEffectIntegrationTest.cpp`: the .cpp gains only the slot
  declaration and the `#include`, because that file is already over the file-length ratchet.
- Fixture: in `tests/data/clap-test-plugin/clap-test-gain.c`, `gain_activate` returns false while
  `CLAP_TEST_GAIN_REFUSE_ACTIVATE` is set.
- First phase, with the variable set only while `ClapEffect` is constructed. The test asserts:
  - the plug-in is loaded and not prepared;
  - `prepareError()` contains "activate() failed";
  - `unavailableReason()` is empty;
  - saving the chain writes a `clap` element with a live `state` child;
  - the control dialog's `clapPrepareStatus` label is not hidden and shows the error.
- Second phase: `reprepare()` runs with the variable unset, then the private `poll` slot is invoked. The
  test asserts the plug-in is prepared, `prepareError()` is empty and the label is hidden.
- `prepareError()` is reached through a `requires`-based helper. The test therefore compiles without the
  fix and fails at runtime instead of failing to build. It has no sleeps, no timing and no skips.

## Commands and exit codes

The log folder is `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-248.r2/logs` (written `$L` below).

| Step | Command | EXIT |
|---|---|---|
| RED build (test only, product unchanged) | `cmake --build build --target clap-test-gain ClapEffectIntegrationTest -j4 > $L/build-01-red.log 2>&1` | 0 |
| RED run | `cd build/tests && ctest -R '^ClapEffectIntegrationTest$' --output-on-failure > $L/test-01-red.log 2>&1` | 8: `Totals: 21 passed, 1 failed`; `the prepare error does not name the failed activate(): '<ClapEffect has no prepareError()>'` |
| GREEN build | `cmake --build build --target clapeffect ClapEffectIntegrationTest zene -j4 > $L/build-02-green.log 2>&1` | 0 |
| GREEN run | `cd build/tests && ctest -R '^ClapEffectIntegrationTest$' --output-on-failure > $L/test-02-green.log 2>&1` | 0 |
| GREEN direct | `cd build/tests && ./ClapEffectIntegrationTest > $L/test-03-green-direct.log 2>&1` | 0: `Totals: 22 passed, 0 failed, 0 skipped`; `PASS : ...testARefusedActivationIsReportedInTheEffectsStatus()` |
| 4b revert | `git diff -- plugins/ClapEffect/ClapEffect.cpp plugins/ClapEffect/ClapEffect.h plugins/ClapEffect/ClapEffectControls.cpp plugins/ClapEffect/ClapEffectControls.h plugins/ClapEffect/ClapEffectControlDialog.cpp > $L/fix.patch && git apply -R $L/fix.patch` | 0 |
| 4b build without the fix | `cmake --build build --target clapeffect ClapEffectIntegrationTest -j4 > $L/build-03-red-reverted.log 2>&1` | 0 |
| 4b run without the fix | `cd build/tests && ctest -R '^ClapEffectIntegrationTest$' --output-on-failure > $L/test-04-red-reverted.log 2>&1` | 8: `Totals: 21 passed, 1 failed`; `FAIL! : ...testARefusedActivationIsReportedInTheEffectsStatus() 'refusal.isEmpty()' returned FALSE. (the prepare error does not name the failed activate(): '<ClapEffect has no prepareError()>')` |
| 4b re-apply | `git apply $L/fix.patch` | 0 |
| 4b build with the fix | `cmake --build build --target clapeffect ClapEffectIntegrationTest zene -j4 > $L/build-04-green-reapplied.log 2>&1` | 0 |
| 4b run with the fix | `cd build/tests && ctest -R '^ClapEffectIntegrationTest$' --output-on-failure > $L/test-05-green-reapplied.log 2>&1` | 0 |
| Family build | `cmake --build build --target ClapHostTest ClapLoaderErrorTest ClapBusMapTest ClapNoteQueueTest ClapInstrumentViewTest ClapTestInstrumentUnitTest -j4 > $L/build-05-family.log 2>&1` | 0 |
| Family run | `cd build/tests && ctest -R 'Clap' --output-on-failure > $L/test-06-family.log 2>&1` | 0: `100% tests passed out of 9` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gates-01.log 2>&1` | 0: `RESULT: PASS` (all 8 rows PASS; complexity and file-length "no new item in your files") |

sha256 of the artefacts:
- `test-04-red-reverted.log`: `9e46a50ed3453ba673036aec74031e134bd919ca1928d37e0e79fc3a3e0ff791`
- `test-05-green-reapplied.log`: `5e66743cb8b18b715083e15f95aea22e53a8e919ad73e668b51c09bde4af2548`
- `fix.patch`: `eb692356b33e4a53bff5efd02edab3db4af280bc64946c36a772d619b0140160`

The first gate run, which DeepSeek ran with logs in its own sandbox, failed `fork-sources` and
`all-sources-reproduce`. The cause was that the new header was untracked: the all-sources recipe is
`git ls-files`. Staging the header fixed both, as the PASS run above shows.

## Registration

- New file `tests/src/plugins/ClapEffectPrepareErrorTest.h`: added to `tests/fork-sources.txt` (with a
  cluster comment) and to `tests/all-sources.txt`.
- The changed product files (`plugins/ClapEffect/*`) and `tests/data/clap-test-plugin/clap-test-gain.c`
  are fork-NEW sources that are already registered. No upstream file changed.
- No `src/gui` or `src/core/Song*`/`*Record*`/`*Undo*`/`*Transport*`/`Take*`/`AudioEngine*` file changed,
  so no screenshot or state-sequence artefact is required. The dialog change lives in the plug-in
  (`plugins/ClapEffect/ClapEffectControlDialog.cpp`), and its label is driven by the regression test above.

Delegation:
- Sonnet run 1 wrote the fixture switch, the companion test header and the registrations, and ran the RED
  build and test.
- DeepSeek ran the GREEN, 4b, family and gate sequence once. Its logs could not be written into the log
  folder (its sandbox mounts it read-only), but the run exposed the untracked-header gate failure.
- Sonnet run 2 reran the whole GREEN, 4b, family and gate sequence with its logs in the log folder.
- I diagnosed the bug, designed the fix, wrote the product change, reviewed every diff, checked the logs,
  and wrote the report, the manifest and the commit.
- Haiku was unavailable this session (usage limit).

## Self-check

- Verdict with evidence: REAL. The cause is `ClapEffect.cpp:103-107` before the fix (prepare result
  dropped) combined with `ClapEffect.h:54` (`unavailableReason()` empty when loaded). The RED run
  `test-04-red-reverted.log` (EXIT 8) shows the effect exposing no error after a refused activation.
- Regression test fails without the fix and passes with it: 4b run without the fix EXIT 8, with it EXIT 0
  (table above). The test is deterministic: it uses an environment switch in the fixture, a direct
  `reprepare()`, and a direct invocation of `poll`. It has no sleeps, timers or threads, and no
  `QSKIP`/`QEXPECT_FAIL`.
- Fix complete, with siblings checked. Both paths into prepare (the constructor and `reprepare()`) go
  through `prepareForEngine()`, so they cannot disagree. `poll()` is the only caller of `reprepare()`
  inside the plug-in, and it announces the change. `ClapInstrument` has the same pattern but was left
  alone as the design requires; see Other findings.
- No collateral damage. Save/load paths are unchanged, `unavailableReason()` is unchanged, and the
  chain's live-state save is asserted by the test. The CLAP family is 9/9 green.
- No limit or check was added that other callers could hit: the change records and displays a status,
  it refuses nothing.
- ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable, the verdict is REAL (cause cited above).
- Completion check: `submit_check.py <worktree> new-p17-248` printed `RESULT: PASS - submit` (EXIT 0,
  `$L/submit-check-01.log`).
- Realtime and undo: no audio-thread change, no new undo step, no control command.
- Gates: `feature_check.py` EXIT 0, all PASS. New functions are small and complexity reports no new item.
  No new file is over 500 lines: the companion header is 159 lines.

## Other findings

- `plugins/ClapInstrument/ClapInstrument.cpp:156` calls `m_plugin.prepare(...)` in the instrument's
  constructor and ignores its result (lines 154-158), so a CLAP instrument that refuses
  activation would also show no status. It was not changed here (out of scope by design); it is the same
  kind of fix for a separate job.
