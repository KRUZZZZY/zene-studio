FIXED

# Cluster new-p17-199 - "An unusable VST3 class is reported as an available instrument"

Finding (Luna's patrol, `plugins/Vst3Instrument/Vst3Instrument.h:91`, historical):
`unavailableReason()` checked only whether the module loaded, while the constructor
deliberately skips the instrument setup for a class that is not an instrument; the
finding also asks for prepare failures to be exposed while the instrument is unusable.

## Verdict: REAL, and fixed at the cause

The contract the override is held to is `include/Instrument.h:259-262`:

```
//! 0.5.0 Q050-018: empty when the instrument is what the project asked for; otherwise why it is only a
//! placeholder (its module, or the plug-in binary a VST/VST3/CLAP wrapper hosts, is not available).
//! The track then keeps the file's original instrument XML and writes it back on save.
virtual QString unavailableReason() const { return {}; }
```

Evidence in the code as it was before the fix:

- `plugins/Vst3Instrument/Vst3Instrument.cpp:106-114` - the constructor takes an explicit
  "not an instrument" branch: it loads the plug-in, warns
  `"is not an instrument; it will not receive MIDI"`, and skips the whole instrument setup.
- `plugins/Vst3Instrument/Vst3Instrument.cpp:115-132` - only in the `else` (real instrument)
  branch are the channel counts applied, the event input configured and the plug-in prepared.
  A refused `prepare()` produced only the `qWarning` at `:130`.
- `plugins/Vst3Instrument/Vst3Instrument.h:92` (before) - the whole override was
  `return m_plugin.isLoaded() ? QString() : QStringLiteral("the VST3 module or class was not found or could not be loaded");`
  so both of those states reported **no** problem.
- Downstream of the hook: `src/tracks/InstrumentTrack.cpp:1425-1432` (`capturePlaceholder()`)
  keeps the file's original XML only when the reason is not empty,
  `src/tracks/InstrumentTrack.cpp:1212-1216` writes that XML back on save,
  `src/core/MissingDevices.cpp:232-236` lists the instrument as a missing device with that
  reason, and `src/core/ControlCommandsProjectFiles.cpp:54` carries the same list in the
  `project.open` reply. So the reason is the only thing that makes the UI (and the agent
  surface) say the instrument is unusable - it was empty, so the UI said nothing.

## Fix

`plugins/Vst3Instrument/Vst3Instrument.h` + `.cpp` (declaration and definition changed together):

- `Vst3Instrument.h:92-95`: `unavailableReason()` is declared (was defined inline), documented.
- `Vst3Instrument.h:187-191`: new `std::atomic<bool> m_prepareFailed{false}` - raised and
  cleared on the GUI thread by the three `prepare()` call sites, read by the reason.
- `Vst3Instrument.cpp:169-189` (the definition), in order:
  1. module/class did not load - unchanged sentence;
  2. `!m_plugin.isInstrument()` -> `"the loaded VST3 class is not an instrument, so it receives no MIDI"`;
  3. `m_prepareFailed` -> `"the VST3 instrument could not be prepared for this sample rate and block size"`;
  4. otherwise empty.
- The flag is set/cleared where a prepare is attempted: constructor
  (`Vst3Instrument.cpp:127-131`), `reprepare()` (`:326-341`), `enableOutputBus()`
  (`:252-260`). A later successful prepare withdraws the reason, so the state is not sticky.

Why a flag and not `!m_plugin.isPrepared()`: "not prepared yet" is also the state of a
brand-new plug-in in a process with no audio engine (`Engine::audioEngine() == nullptr`, so
the constructor never prepares), and of the deliberate `release()` in
`Vst3InstrumentIntegrationTest`. Only a prepare the host actually attempted and lost is a
failure, so only that is reported. It also keeps `unavailableReason()` free of any new
string state shared across threads: the reason is still built from the plug-in's own query
plus one relaxed atomic load.

## Regression test (fails without the fix, passes with it)

`tests/src/plugins/Vst3InstrumentIntegrationTest.cpp` (existing binary for this area):

- `testAnEffectClassNamedAsAnInstrumentSaysWhyItIsUnavailable()` (`:584`): builds the product
  key a project file carries for the SDK's own gain **effect** (`AGain Sample Accurate`,
  the fixture `tests/data/vst3-test-effect`), loads it through
  `InstrumentTrack::loadInstrument()` -> the real `vst3instrument` module entry point, then
  asserts the preconditions (`isLoaded()`, `!isInstrument()`), that the reason is non-empty
  and names "not an instrument", and as a control that the same path with the instrument
  fixture keeps the reason empty.
- `testAFailedPrepareIsTheUnavailableReasonUntilItRecovers()` (`:618`): constructs the
  instrument while the fixture refuses `setupProcessing()` (`VST3_TEST_INSTRUMENT_FAIL_PREPARE`,
  the switch added by cluster new-p12-281), asserts the plug-in is not prepared and the
  reason is non-empty; then, with the switch off, drives the shipped recovery path - one
  audio block (the audio thread records the re-prepare request) plus
  `QMetaObject::invokeMethod(instrument, "poll", ...)` (GUI thread) - and asserts the
  plug-in is prepared and the reason is empty again.
- Test support: `makeInstrumentFrom(track, bundle, className)` (`:369`) is
  `makeInstrument`'s body factored out so a test can name any class; `makeInstrument` keeps
  its old behaviour. `tests/CMakeLists.txt` gives the target
  `VST3_TEST_EFFECT_BUNDLE` and a dependency on `vst3-test-effect` - registration reason in
  `tests/upstream-modifications.txt`.

Test matrix (procedure step 3):

| Path | Driven by | Assertion |
|---|---|---|
| normal | instrument fixture, prepared | reason empty (control, in test 1) |
| failure: wrong class kind | effect bundle named as an instrument | reason non-empty, names the cause |
| failure: prepare refused | fixture env switch at construction | reason non-empty |
| reconfiguration / recovery | env off, one block + `poll()` -> `reprepare()` | prepared, reason empty |
| exhaustion | n/a - the fix adds no limit; `MaxPrepareAttempts` untouched | - |
| audio thread | no code added on that path; flag written only from GUI-thread prepare sites | `Vst3InstrumentTest::testProcessAllocatesNothing` still passes |
| platform | no platform-specific code; the fixture bundles are the existing three-platform targets | builds here on Linux/Qt 6 |

Determinism: no sleep, no timer wait, no wall clock. The failing prepare is a fixture
environment value read inside `setupProcessing()`; `poll()` is invoked directly rather than
waited for.

## RED (before the product change)

```
$ cmake --build build --target vst3instrument vst3-test-instrument vst3-test-effect Vst3InstrumentIntegrationTest -j4
                                                              # log: build-1-red.log   EXIT=2
    undefined reference to `lmms::Vst3Instrument::reprepare()'
```

That link error was the first draft of the test calling `reprepare()` directly (the class's
out-of-line symbols live in the module, not in the test binary); the test now drives the
same path through `play()` + `poll()`, which is what the product does.

```
$ cmake --build build --target Vst3InstrumentIntegrationTest -j4
                                                              # log: build-2-red.log   EXIT=0
$ cd build/tests && ./Vst3InstrumentIntegrationTest \
      testAnEffectClassNamedAsAnInstrumentSaysWhyItIsUnavailable \
      testAFailedPrepareIsTheUnavailableReasonUntilItRecovers
                                                              # log: test-1-red.log    EXIT=2
QWARN  : ...testAnEffectClassNamedAsAnInstrumentSaysWhyItIsUnavailable() VST3: ".../vst3-test-effect.vst3"
         "AGain Sample Accurate" is not an instrument; it will not receive MIDI
FAIL!  : ...testAnEffectClassNamedAsAnInstrumentSaysWhyItIsUnavailable()
         '!instrument->unavailableReason().isEmpty()' returned FALSE.
         (a VST3 effect class named as an instrument was reported as an available instrument)
QWARN  : ...testAFailedPrepareIsTheUnavailableReasonUntilItRecovers() VST3: ".../vst3-test-instrument.vst3"
         "Zene VST3 Test Instrument" could not be prepared: "setupProcessing() failed"
FAIL!  : ...testAFailedPrepareIsTheUnavailableReasonUntilItRecovers()
         '!instrument->unavailableReason().isEmpty()' returned FALSE.
         (an instrument that could not be prepared was reported as available)
Totals: 2 passed, 2 failed, 0 skipped, 0 blacklisted
```

## GREEN (with the fix)

```
$ cmake --build build --target vst3instrument Vst3InstrumentIntegrationTest -j4
                                                              # log: build-3-green.log  EXIT=0
$ cd build/tests && ./Vst3InstrumentIntegrationTest <the two cases>
                                                              # log: test-2-green.log   EXIT=0
PASS   : lmms::Vst3InstrumentIntegrationTest::testAnEffectClassNamedAsAnInstrumentSaysWhyItIsUnavailable()
PASS   : lmms::Vst3InstrumentIntegrationTest::testAFailedPrepareIsTheUnavailableReasonUntilItRecovers()
$ cd build/tests && ./Vst3InstrumentIntegrationTest           # log: test-3-full-binary.log EXIT=0
Totals: 22 passed, 0 failed, 0 skipped, 0 blacklisted, 3229ms
```

## Step 4b - the test catches the bug (revert, rebuild, run; restore, rebuild, run)

```
$ git diff -- plugins/Vst3Instrument/Vst3Instrument.cpp plugins/Vst3Instrument/Vst3Instrument.h \
      > logs/fix.patch                                        # DIFF_EXIT=0
$ git apply -R logs/fix.patch                                 # APPLY_REVERSE_EXIT=0   (log: 4b-apply-reverse.log)
$ cmake --build build --target vst3instrument Vst3InstrumentIntegrationTest -j4
                                                              # log: build-5-red-reverted.log BUILD_EXIT=0
$ cd build/tests && ./Vst3InstrumentIntegrationTest <the two cases>
                                                              # log: test-7-red-reverted.log TEST_EXIT=2
FAIL!  : ...testAnEffectClassNamedAsAnInstrumentSaysWhyItIsUnavailable()
         '!instrument->unavailableReason().isEmpty()' returned FALSE.
FAIL!  : ...testAFailedPrepareIsTheUnavailableReasonUntilItRecovers()
         '!instrument->unavailableReason().isEmpty()' returned FALSE.
Totals: 2 passed, 2 failed, 0 skipped, 0 blacklisted
$ git apply logs/fix.patch                                    # APPLY_FORWARD_EXIT=0  (log: 4b-apply-forward.log)
$ cmake --build build --target vst3instrument Vst3InstrumentIntegrationTest -j4
                                                              # log: build-6-green-restored.log BUILD_EXIT=0
$ cd build/tests && ./Vst3InstrumentIntegrationTest <the two cases>
                                                              # log: test-8-green-restored.log TEST_EXIT=0
PASS   : ...testAnEffectClassNamedAsAnInstrumentSaysWhyItIsUnavailable()
PASS   : ...testAFailedPrepareIsTheUnavailableReasonUntilItRecovers()
Totals: 4 passed, 0 failed, 0 skipped, 0 blacklisted
```

## The affected family

```
$ cmake --build build --target Vst3InstrumentTest Vst3InstrumentFixtureProbe Vst3HostTest Vst3BusMapTest \
      Vst3ChunkProbeTest Vst3EffectIntegrationTest Vst3EditorTest MissingDevicesPreserveTest \
      MissingDevicesRound2Test InstrumentLatencyPdcTest ControlHostedBusLayoutTest -j4
                                                              # log: build-4-family.log EXIT=0
$ cd build/tests && ctest -R 'Vst3|MissingDevices|InstrumentLatency|ControlHostedBus' --output-on-failure
                                                              # log: test-5-family.log  EXIT=0
 1/12 ControlHostedBusLayoutTest .......... Passed
 2/12 MissingDevicesPreserveTest .......... Passed
 3/12 MissingDevicesRound2Test ............ Passed
 4/12 InstrumentLatencyPdcTest ............ Passed
 5/12 Vst3BusMapTest ...................... Passed
 6/12 Vst3HostTest ........................ Passed
 7/12 Vst3ChunkProbeTest .................. Passed
 8/12 Vst3EffectIntegrationTest ............ Passed
 9/12 Vst3EditorTest ...................... Passed
10/12 Vst3InstrumentFixtureProbe ......... Passed
11/12 Vst3InstrumentTest ................. Passed
12/12 Vst3InstrumentIntegrationTest ....... Passed
100% tests passed out of 12
```

Before those targets were built, the same `ctest` selection reported them "Not Run"
(`test-4-family.log`, EXIT=8) - missing executables in this build tree, not failures; the
build above is what made them runnable.

`Vst3InstrumentTest` on its own: `18 passed, 0 failed, 5 skipped` (`test-6-vst3instrumenttest.log`,
EXIT=0); the five skips are its pre-existing third-party-plug-in cases (Surge XT, Dexed,
Vitalium, JC303, Vaporizer2), whose farm is not installed on this box.

## Gates

```
$ python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
                                                              # log: gates-feature-check.log
feature-check kads-new-p17-199 (base 8e48d6bd3, 5 changed files)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
GATES_EXIT=0
```

The same check after this report was committed (6 changed files, the report included),
log `gates-feature-check-2.log`:

```
feature-check kads-new-p17-199 (base 8e48d6bd3, 6 changed files)
  ... the same eight PASS lines ...
RESULT: PASS
GATES_EXIT=0
```

## Callers and siblings checked

- Every caller of `Instrument::unavailableReason()` for instruments:
  `src/tracks/InstrumentTrack.cpp:1212` (save), `:1413` (legacy VST2 conversion - not a VST3
  path), `:1429-1435` (`capturePlaceholder()`), `src/core/MissingDevices.cpp:232-236`
  (the notice and the `project.open` reply). All of them treat "non-empty" as "placeholder",
  which is exactly the state this fix now reports; none of them reads the string's contents.
- Siblings: `plugins/Vst3Effect/Vst3Effect.h:54` keeps the same one-line form. It is not the
  same bug - an effect class loaded as an effect is what the project asked for, and an
  effect is never given MIDI by design (`plugins/Vst3Effect/Vst3Host.cpp:485` and `:530` set
  `ProcessData::inputEvents = nullptr` for a non-instrument). `plugins/VstEffect/VstEffect.h:69`
  and `plugins/Vestige/Vestige.h:88` ask about their own wrapper's state only, which is their
  whole failure mode. Left unchanged: they are other hosts, not this defect.
- No control command was added; no control-command count changes. `ControlRegistry.cpp:251`
  schema validation is untouched.

## Collateral damage

- Old projects load exactly as before: the first two branches of the reason are unchanged
  for a loaded instrument class, and the third is only true when this session's prepare
  actually failed. All 12 family tests pass, including `MissingDevicesPreserveTest`, which
  pins that a present VST3 device is not turned into a placeholder
  (`tests/src/core/MissingDevicesPreserveTest.cpp:301-357`, `presentDevicesAreUntouched()`).
- A project that names an effect class as an instrument now keeps its original `<instrument>`
  XML (`InstrumentTrack.cpp:1212-1216`) and is listed by the missing-device notice with the
  reason - which is the intended Q050-018 behaviour for a device this session cannot use,
  and the answer the finding asks for.
- A transient prepare failure at load time makes the track a placeholder; the moment a later
  prepare succeeds the reason clears and the normal save path is used again
  (`InstrumentTrack.cpp:1211-1219` checks the reason on every save), so no user data is lost
  once the instrument is usable.
- Realtime: nothing added to `processImpl()`, `forwardOutputEvents()`, `handleMidiEvent()`
  or `modulateNote()`. `unavailableReason()` allocates a `QStringLiteral` copy as it already
  did, and is only called from GUI/control-thread code (project load, save, missing-device
  collection). The new flag is a single relaxed atomic store on GUI-thread prepare paths.
- Undo: unchanged - no command, no undoable state touched.

## Other findings (not fixed here)

- `plugins/Vst3Effect/Vst3Effect.h:54` and `plugins/ClapInstrument`'s equivalent could report
  a prepare failure the same way; that is a different host and a different finding.
- An **instrument** class that declares no event input bus (`HostedPlugin::eventInputBusIndex() < 0`,
  `plugins/Vst3Effect/Vst3Host.h:199`) is also a track no MIDI can reach, and still
  reports no reason. Out of this finding's stated scope (it names a wrong class kind and
  prepare failures); worth its own card.
- A VST3 class that lies about its category and declares an event bus would still be given
  MIDI; `receivesMidi()` is only true after a prepare, so it cannot be used to widen the
  check without flagging every unprepared plug-in.

## Self-check

- **The verdict is REAL, with code that shows it.** `include/Instrument.h:259-262` states the
  contract; `plugins/Vst3Instrument/Vst3Instrument.cpp:106-114` is the skipped setup and
  `Vst3Instrument.h:92` (before) the reason that said nothing about it.
- **The regression test fails without the product change and passes with it.** Reverted:
  `git apply -R logs/fix.patch` (EXIT=0), rebuild (`build-5-red-reverted.log`, EXIT=0), run
  (`test-7-red-reverted.log`, **EXIT=2**, two FAIL lines above). Restored:
  `git apply logs/fix.patch` (EXIT=0), rebuild (`build-6-green-restored.log`, EXIT=0), run
  (`test-8-green-restored.log`, **EXIT=0**, 4 passed).
- **The test is deterministic.** No sleep and no wall-clock: the refused prepare is a fixture
  environment value, the recovery is one `play()` plus a direct `poll()` invocation through
  the meta-object, and the assertions read return values.
- **The fix is at the cause and complete.** The cause is the override's one-condition check
  (`Vst3Instrument.h:92` before); it now answers for all three ways the host can hold an
  unusable plug-in, and the flag is cleared wherever a prepare succeeds, so the reason is
  withdrawn when the instrument becomes usable.
- **No weakened test or gate.** No `QSKIP`/`QEXPECT_FAIL`/`@skip` was added; the only skips
  in the family are the pre-existing third-party-plug-in rows of `Vst3InstrumentTest`. Gate
  limits and baselines are untouched (`feature_check.py` PASS).
- **No collateral damage.** Every reader of the hook was checked and keeps its meaning
  (section "Callers and siblings checked"): `capturePlaceholder()` still preserves only
  devices this session cannot use, save still writes the live settings whenever the reason is
  empty (`src/tracks/InstrumentTrack.cpp:1212-1219`), and the legacy VST2 conversion path
  (`:1413`) is untouched. `MissingDevicesPreserveTest` (present devices report nothing, save
  unchanged) passes, as do the other 11 tests of the family (`test-5-family.log`, EXIT=0).
  The fix adds no limit, so no caller can "legitimately exceed" anything.
- **The ALREADY-FIXED/FALSE-POSITIVE ASK does not apply.** The verdict is REAL; the code that
  shows it is `include/Instrument.h:259-262` (the contract), `Vst3Instrument.cpp:106-114`
  (the skipped instrument setup) and `Vst3Instrument.h:92` before the fix (the reason that
  did not mention it).
- **Registration.** `plugins/Vst3Instrument/*` and
  `tests/src/plugins/Vst3InstrumentIntegrationTest.cpp` were already in
  `tests/fork-sources.txt`; the inherited `tests/CMakeLists.txt` change is registered in
  `tests/upstream-modifications.txt` (both list files end with a newline).

## Files changed

- `plugins/Vst3Instrument/Vst3Instrument.h` - the declaration and `m_prepareFailed`.
- `plugins/Vst3Instrument/Vst3Instrument.cpp` - the reason and its three set/clear sites.
- `tests/src/plugins/Vst3InstrumentIntegrationTest.cpp` - `makeInstrumentFrom` and the two
  regression cases.
- `tests/CMakeLists.txt` - the effect-fixture bundle path and dependency for that target.
- `tests/upstream-modifications.txt` - the registration line for the CMake change.
- `docs/qwen-fixes-2026-10/cluster-new-p17-199.md` - this report.
