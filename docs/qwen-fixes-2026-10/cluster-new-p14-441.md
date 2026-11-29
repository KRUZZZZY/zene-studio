FIXED

# new-p14-441: a failed initial CLAP instrument prepare was hidden and retried repeatedly

## Verdict: REAL

Evidence on the base commit (3f0657056d):

- `plugins/ClapInstrument/ClapInstrument.cpp` constructor (old lines 154-158) called `m_plugin.prepare(...)` and dropped
  both the result and the `error` string.
- `ClapInstrument.h:92` `unavailableReason()` reports only `m_plugin.isLoaded()`, so a loaded-but-unprepared instrument
  looks available.
- `processImpl` (old line 323-331) set `m_needsReprepare` on every unprepared block; `poll()` (old line 412) called
  `reprepare()`, which logged the failure and cleared the flag (old line 243); the next block set it again. That is the
  100 ms retry loop of the finding.
- Reproduced: the new test failed on the base code (RED below).

## Fix (`plugins/ClapInstrument/`)

- `prepareForEngine()` (new, used by the constructor and `reprepare()`) keeps the result: `m_prepareFailed` (atomic),
  `m_prepareError`, and the configuration that failed (rate, block size). It logs the error and emits
  `prepareStateChanged()` when the state flips.
- `processImpl` no longer sets `m_needsReprepare` once a prepare failed (one relaxed atomic load; nothing new on the
  audio thread that allocates, locks or logs).
- `poll()` uses `retryDue()`: a plug-in-requested restart still retries; after a failure the only automatic retry is
  for a changed engine sample rate or block size. `reprepare()` stays the explicit retry.
- Public `prepareFailed()` / `prepareError()` accessors; `ClapInstrumentView` shows a `clapPrepareStatus` line with the
  error while failed and hides it after a successful retry.
- `unavailableReason()` is deliberately unchanged: `InstrumentTrack.cpp:1210,1427` use it to decide that an instrument
  is a placeholder whose original XML is written back on save, which would drop the edits of a plug-in that did load.

Test fixture (`tests/data/clap-test-plugin/clap-test-instrument.c`): new env switch
`CLAP_TEST_INSTRUMENT_ACTIVATE_FAIL` makes `activate()` return false (read at each activate, so a test can clear it).

## Regression tests (`tests/src/plugins/ClapInstrumentViewTest.cpp`)

- `failedInitialPrepareDoesNotRetryUntilAsked`: failed prepare -> silent block, `needsReprepare()` stays false, a `poll()`
  with the plug-in now willing does not retry, explicit `reprepare()` recovers and renders the note.
- `failedInitialPrepareIsShownAndClearsOnRetry`: the view shows the failure and clears it after a successful retry.
- No sleeps or timing: env switch, direct `processImpl`, `poll` invoked by `QMetaObject::invokeMethod`. They use only API
  that exists on the base (the red build succeeds). No `QSKIP` added.

## Commands (copied from my logs; logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-441.r1/logs)

RED (test + fixture, base product code):
- `cmake --build build --target ClapInstrumentViewTest clap-test-instrument -j4` EXIT=0 (build-red.log)
- `cd build/tests && ctest -R ClapInstrumentViewTest --output-on-failure` EXIT=8 (test-red.log): 9 passed, 2 failed:
  `'!instrument.needsReprepare()' returned FALSE` and `'status != nullptr' returned FALSE`.

GREEN:
- `cmake --build build --target ClapInstrumentViewTest clapinstrument clap-test-instrument -j4` EXIT=0 (build-green.log)
- `ctest -R ClapInstrumentViewTest` passed (test-green.log).
- Family: `ctest -R "ClapTestInstrument|ClapHostTest|ClapEffectIntegration|ClapInstrumentView"` after building
  ClapHostTest, ClapEffectIntegrationTest, ClapInstrumentViewTest, ClapTestInstrumentUnitTest: ClapHostTest,
  ClapEffectIntegrationTest, ClapInstrumentViewTest Passed (test-family.log); ClapTestInstrumentStateTest,
  ...EventCountTest, ...ActivationCountersTest Passed, build EXIT=0, ctest EXIT=0 (build-unit.log, test-unit.log).
  ClapBusMapTest, ClapNoteQueueTest, ClapLoaderErrorTest were not built or run (they do not include the changed files).

4b (prove the test catches the bug):
- `git diff -- plugins/ClapInstrument > logs/fix.patch && git apply -R logs/fix.patch` EXIT=0
- rebuild `--target ClapInstrumentViewTest clapinstrument` EXIT=0; `ctest -R ClapInstrumentViewTest` EXIT=8
  (test-red2.log: the same 2 FAIL! lines, 9 passed, 2 failed)
- `git apply logs/fix.patch` EXIT=0; rebuild EXIT=0; `ctest -R ClapInstrumentViewTest` EXIT=0 (test-green2.log).

Gates: `feature_check.py` EXIT=0, RESULT: PASS (gates-1.log): fork-sources, all-sources-reproduce,
no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS.

## Not verified

- The changed-configuration automatic retry in `retryDue()` has no test: the test engine cannot change its sample rate
  or block size deterministically. It is a two-comparison condition, reviewed by reading only.
- No TSan locally. Race reasoning: `m_prepareFailed` is an atomic written on the GUI thread and read relaxed on the
  audio thread; `m_prepareError` and the failed-configuration fields are GUI-thread only (written in the constructor and
  `reprepare()`, read in `poll()` and the view).
- No screenshot: the change is in `plugins/ClapInstrument/ClapInstrumentView.cpp`, not `src/gui`; the view line is
  covered by the second test.

## Self-check

- Fails reverted, passes fixed: 4b above. Reverted product code: ctest EXIT=8, 2 FAIL! lines (test-red2.log); fix
  reapplied: ctest EXIT=0 (test-green2.log). The red build succeeded (EXIT=0): the test uses only API present on the base.
- Deterministic: failure injected with the fixture env switch `CLAP_TEST_INSTRUMENT_ACTIVATE_FAIL` (read in `activate()`),
  `processImpl` called directly, `poll` called through `QMetaObject::invokeMethod(..., Qt::DirectConnection)`; no sleeps,
  timers or threads.
- Complete: callers of the prepare path are the constructor and `reprepare()`, both now go through `prepareForEngine()`;
  the audio-thread request site is `processImpl`; the consumer is `poll()`. The sibling effect host and AU instrument
  share the old pattern (see Other findings); the VST3 instrument already bounds retries. Those are different plug-in
  types outside this finding and are left unchanged.
- No collateral: `unavailableReason()`, saveSettings/loadSettings and the .mmp format are untouched, so saved projects
  load and save as before (and `InstrumentTrack.cpp:1210,1427` do not turn a prepared-failed instrument into a
  placeholder). Successful prepares behave exactly as before; `retryDue()` keeps the plug-in-requested restart path.
- Verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE.
- Audio thread: `processImpl` gained one relaxed atomic load and removed a store; no allocation, lock or logging.
- Registration: no new product file; changed files are already registered (gate `fork-sources` PASS).
- No new control command, no save-format change.

## Other findings (not fixed here)

- `plugins/ClapEffect/ClapEffect.cpp:108,162-169,217`: the CLAP effect host ignores the initial prepare result and has the
  same set-flag / poll / clear-flag retry loop. `plugins/AuInstrument/AuInstrument.cpp:103,148,157,205` has the same
  shape. `Vst3Instrument` already bounds retries (`mayPrepareAgain()`).

Delegation: Haiku ran the RED build/test, the GREEN build/test and the family run (the family run's target list was
wrong, so I built and ran ClapTestInstrumentUnitTest and the 4b revert/reapply cycle myself). I read both Haiku reports
against the logs.
