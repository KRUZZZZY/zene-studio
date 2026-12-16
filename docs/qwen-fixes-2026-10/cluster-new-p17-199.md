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
- Downstream of the hook: `src/tracks/InstrumentTrack.cpp:1430-1437` (`capturePlaceholder()`)
  keeps the file's original XML only when the reason is not empty,
  `src/tracks/InstrumentTrack.cpp:1212-1221` writes that XML back on save,
  `src/core/MissingDevices.cpp:232-236` lists the instrument as a missing device with that
  reason, and `src/core/ControlCommandsProjectFiles.cpp:54` carries the same list in the
  `project.open` reply. So the reason is the only thing that makes the UI (and the agent
  surface) say the instrument is unusable - it was empty, so the UI said nothing.

## Fix

`plugins/Vst3Instrument/Vst3Instrument.h` + `.cpp` (declaration and definition changed together):

- `Vst3Instrument.h:92-95`: `unavailableReason()` is declared (was defined inline), documented.
- `Vst3Instrument.h:187-191`: new `std::atomic<bool> m_prepareFailed{false}` - raised and
  cleared on the GUI thread by the three `prepare()` call sites, read by the reason.
- `Vst3Instrument.cpp:173-193` (the definition), in order:
  1. module/class did not load - unchanged sentence;
  2. `!m_plugin.isInstrument()` -> `"the loaded VST3 class is not an instrument, so it receives no MIDI"`;
  3. `m_prepareFailed` -> `"the VST3 instrument could not be prepared for this sample rate and block size"`;
  4. otherwise empty.
- The flag is set/cleared where a prepare is attempted: constructor
  (`Vst3Instrument.cpp:127-136`), `reprepare()` (`:329-355`), `enableOutputBus()`
  (`:264-273`). A later successful prepare withdraws the reason, so the state is not sticky.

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

---

# Round 2 - the reviewer's data-loss case (same cluster, same branch)

Reviewer: *"When initial preparation fails during project load, the original instrument XML is retained. If
preparation subsequently succeeds, the user edits the instrument, and a later preparation fails, saving
selects the retained original XML instead of the edited instrument state."*

## Verdict: REAL - a second defect, in the same feature, and fixed

Round 1 made a failed `prepare()` visible through `unavailableReason()` - correctly, but that hook is also
the **placeholder** switch: `src/tracks/InstrumentTrack.cpp:1430-1437` keeps the file's XML while the reason
is non-empty, and `:1212` wrote it back **whenever the reason was non-empty at save time**. Before round 1
the reason only ever meant "this session could not load the device at all", so a placeholder that stayed was
right. Round 1 added a reason that can come and go, which is what the reviewer reproduced:

1. project load, `prepare()` refused -> reason non-empty -> the file's `<instrument>` XML is kept;
2. the plug-in recovers -> reason empty;
3. the user edits the instrument (level 0.5 -> 0.75), the plug-in holds the new value;
4. a **second** `prepare()` failure -> reason non-empty again (`Vst3Instrument.cpp:346`);
5. save -> `:1212` saw a non-empty reason and wrote the **load-time snapshot** (0.5) over the edit.

The root cause is a conflation: *"the instrument is unusable now"* was used as a proxy for *"the file's XML
is still the better record of this device"*. Those are different questions once a reason can clear.

## Fix

- `include/Instrument.h:264-271` - a new question, `virtual bool keepPlaceholderOnSave() const`, whose
  default is `!unavailableReason().isEmpty()`. Every other instrument - `DummyInstrument`, `Vestige`,
  `VstEffect`, the CLAP/LV2 hosts - behaves exactly as before, because their reason never clears.
- `src/tracks/InstrumentTrack.cpp:1212-1221` - save asks both: the device must still be unusable **and**
  the placeholder must still be the better record (`placeholderStandsIn`).
- `plugins/Vst3Instrument/Vst3Instrument.cpp:173-193` (the reason, unchanged in behaviour) and `:195-201`
  (the override): `keepPlaceholderOnSave()` is true only while `!m_everPrepared && !unavailableReason().isEmpty()`.
  `m_everPrepared` (`Vst3Instrument.h:197-199`) is a sticky atomic set by the three successful `prepare()`
  sites (constructor `:129`, `reprepare()` `:354`, `enableOutputBus()` `:272`).
  `unavailableReason()` keeps reporting a later failure in full - the notice and `project.open` still say
  the device is unusable; what changes is only that the load-time XML no longer overwrites the live state.

Nothing is added to the audio thread (both new members are written on GUI-thread prepare paths and read by
the save path), no control command, no undo step.

## The regression the reviewer asked for

`tests/src/plugins/Vst3InstrumentIntegrationTest.cpp:700-793`,
`testARecoveredInstrumentKeepsItsEditsWhenAPrepareFailsAgain()`, driven entirely through the product:

| Phase | What is driven | What is asserted |
|---|---|---|
| A | a real project saved with `Song::saveProjectFile()` | the writer produced the file |
| B | `Song::loadProject()` with `VST3_TEST_INSTRUMENT_FAIL_PREPARE=1` | not prepared; `preservedInstrument()` **non-null** (the original XML is kept); reason non-empty; the kept XML says level 0.5 |
| C | one block + `poll()` (the shipped re-prepare path) | prepared; reason empty |
| D | the user's edit: `parameterModel(0)->setValue(0.75)`, then `poll()` (the 100 ms mirror, called directly) | the plug-in's state now carries 0.75 |
| E | a **second** failure: release + one block + `poll()` | not prepared; reason non-empty again |
| F | save through the project writer (`InstrumentTrack::saveState`) | the `<instrument>` element is the **live** state: `<parameter id="100">` is `0.75`, not the snapshot's `0.5` |
| G | reload: `restoreState()` into a fresh instrument of the same class | the parameter model is 0.75, not the fixture's 0.5 |

Determinism: the failures are the fixture's own environment switch (`VST3_TEST_INSTRUMENT_FAIL_PREPARE`,
read inside `setupProcessing()`), recovery/edit are one `play()` plus a direct
`QMetaObject::invokeMethod(instrument, "poll", ...)` - no sleep, no timer wait, no wall clock.

### RED (product change absent - the reviewer's bug, reproduced)

The first draft of the test did not compile (`value()` is a template); that log is `build-1-red.log`
(EXIT=2) and is kept for honesty. With it fixed:

```
$ cmake --build build --target vst3instrument Vst3InstrumentIntegrationTest -j4
                                                   # log: build-2-red.log  EXIT=0
$ cd build/tests && ./Vst3InstrumentIntegrationTest testARecoveredInstrumentKeepsItsEditsWhenAPrepareFailsAgain
                                                   # log: test-2-red.log   EXIT=1
QWARN  : ... could not be prepared: "setupProcessing() failed"          (phase B, deliberate)
QWARN  : ... re-prepare failed: "setupProcessing() failed"              (phase E, deliberate)
FAIL!  : ...testARecoveredInstrumentKeepsItsEditsWhenAPrepareFailsAgain() Compared values are not the same
   Actual   (savedParameterValue(instrumentElement, levelId)): "0.5"
   Expected (QStringLiteral("0.75"))                         : "0.75"
   Loc: [../../tests/src/plugins/Vst3InstrumentIntegrationTest.cpp(779)]
Totals: 2 passed, 1 failed, 0 skipped, 0 blacklisted
```

That is the reviewer's sentence with numbers: the save wrote the retained original (0.5) over the edit (0.75).

### GREEN

```
$ cmake --build build --target zene vst3instrument vst3effect vst3-test-instrument vst3-test-effect \
      kicker amplifier Vst3InstrumentIntegrationTest Vst3InstrumentTest Vst3InstrumentFixtureProbe \
      Vst3HostTest Vst3BusMapTest Vst3ChunkProbeTest Vst3EffectIntegrationTest Vst3EditorTest \
      MissingDevicesPreserveTest MissingDevicesRound2Test InstrumentLatencyPdcTest ControlHostedBusLayoutTest -j4
                                                   # log: build-3-green.log EXIT=0  (include/Instrument.h rebuild)
$ cd build/tests && ./Vst3InstrumentIntegrationTest testARecoveredInstrumentKeepsItsEditsWhenAPrepareFailsAgain
                                                   # log: test-3-green.log  EXIT=0
PASS   : ...testARecoveredInstrumentKeepsItsEditsWhenAPrepareFailsAgain()
Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted
$ cd build/tests && ./Vst3InstrumentIntegrationTest    # log: test-4-full-binary.log EXIT=0
Totals: 23 passed, 0 failed, 0 skipped, 0 blacklisted
$ cd build/tests && ctest -R 'Vst3|MissingDevices|InstrumentLatency|ControlHostedBus' --output-on-failure
                                                   # log: test-5-family.log EXIT=0
100% tests passed out of 12
```

### Round 2, step 4b (revert only the round-2 product files, rebuild, run; restore, rebuild, run)

`fix.patch` here is the diff of `include/Instrument.h`, `src/tracks/InstrumentTrack.cpp` and
`plugins/Vst3Instrument/Vst3Instrument.{h,cpp}` - the round-1 commits stay, only round 2 is reversed:

```
$ git diff -- include/Instrument.h src/tracks/InstrumentTrack.cpp \
      plugins/Vst3Instrument/Vst3Instrument.h plugins/Vst3Instrument/Vst3Instrument.cpp > logs/fix.patch
                                                   # DIFF_EXIT=0
$ git apply -R logs/fix.patch                      # APPLY_REVERSE_EXIT=0   (log: 4b-apply-reverse.log)
$ cmake --build build --target vst3instrument Vst3InstrumentIntegrationTest -j4
                                                   # log: build-4-red-reverted.log EXIT=0
$ cd build/tests && ./Vst3InstrumentIntegrationTest testARecoveredInstrumentKeepsItsEditsWhenAPrepareFailsAgain
                                                   # log: test-6-red-reverted.log  EXIT=1
FAIL!  : ... Actual (savedParameterValue(instrumentElement, levelId)): "0.5"
           Expected (QStringLiteral("0.75")): "0.75"
Totals: 2 passed, 1 failed, 0 skipped, 0 blacklisted
$ git apply logs/fix.patch                         # APPLY_FORWARD_EXIT=0  (log: 4b-apply-forward.log)
$ cmake --build build --target zene vst3instrument ... <the 18 targets above> -j4
                                                   # log: build-5-green-restored.log EXIT=0
$ cd build/tests && ./Vst3InstrumentIntegrationTest testARecoveredInstrumentKeepsItsEditsWhenAPrepareFailsAgain
                                                   # log: test-7-green-restored.log EXIT=0 (3 passed)
$ cd build/tests && ./Vst3InstrumentIntegrationTest    # log: test-8-full-binary.log EXIT=0 (23 passed)
$ cd build/tests && ctest -R 'Vst3|MissingDevices|InstrumentLatency|ControlHostedBus' --output-on-failure
                                                   # log: test-9-family.log EXIT=0 (12/12)
```

## Callers and siblings checked (round 2)

- `keepPlaceholderOnSave()` has exactly one caller: `InstrumentTrack::saveTrackSpecificSettings()`
  (`src/tracks/InstrumentTrack.cpp:1215-1216`). `capturePlaceholder()` (`:1430-1437`) and
  `MissingDevices::collect()` (`src/core/MissingDevices.cpp:232-236`) keep using `unavailableReason()`, so
  the device is still listed, with its reason, while it is unusable - only the write-back changed.
- The other two `unavailableReason()` readers in `InstrumentTrack` (`:1418`, the legacy VST2 conversion) are
  untouched: that path rejects a conversion, it does not save a placeholder.
- `EffectChain` (`src/core/EffectChain.cpp:60,169,239`) has its own preserved-XML mechanism for effects; it
  does not go through `Instrument`, and an effect's wrapper has no "recovering" state this fix creates.
- Every other `Instrument` subclass inherits the default, which is byte-identical to the pre-round-2
  condition; `DummyInstrument` (an always-unavailable placeholder) therefore still writes back the file's
  XML, which is what `MissingDevicesPreserveTest` asserts and that test still passes.
- No new state is read on the audio thread: `m_everPrepared` is written by the three GUI-thread prepare
  sites and read by the save path only.

## Gates (round 2)

```
$ python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
                                                   # log: gates-feature-check.log
feature-check kads-new-p17-199 (base 8e48d6bd3, 8 changed files)
  PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
        no-tautology / doc-figures / complexity / file-length
RESULT: PASS
GATES_EXIT=0
```

Registration: the two inherited files this round changes are registered in
`tests/upstream-modifications.txt` (`include/Instrument.h`, `src/tracks/InstrumentTrack.cpp`), each with its
reason; the file ends with a newline.

## Gates (round 1)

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
  `src/tracks/InstrumentTrack.cpp:1212` (save), `:1418` (legacy VST2 conversion - not a VST3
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

## Reviewer housekeeping (round 2)

- The untracked `Testing/` directory the review saw is not in the worktree's `git status`
  now, and nothing this session removed or added anything under it or under `build/` except
  build outputs; no `git clean`, no deletions.
- Every log of this round is in the designated folder
  `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-199.r2/logs/` (writable here):
  `build-1-red.log` .. `build-5-green-restored.log`, `test-2-red.log` ..
  `test-9-family.log`, `4b-apply-reverse.log`, `4b-apply-forward.log`, `fix.patch`,
  `gates-feature-check.log`, `gates-feature-check-2.log`, `submit-check-1.log`,
  `proof.json`.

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
  empty (`src/tracks/InstrumentTrack.cpp:1212-1221`), and the legacy VST2 conversion path
  (`:1418`) is untouched. `MissingDevicesPreserveTest` (present devices report nothing, save
  unchanged) passes, as do the other 11 tests of the family (`test-5-family.log`, EXIT=0).
  The fix adds no limit, so no caller can "legitimately exceed" anything.
- **The ALREADY-FIXED/FALSE-POSITIVE ASK does not apply.** The verdict is REAL; the code that
  shows it is `include/Instrument.h:259-262` (the contract), `Vst3Instrument.cpp:106-114`
  (the skipped instrument setup) and `Vst3Instrument.h:92` before the fix (the reason that
  did not mention it).
- **Registration.** `plugins/Vst3Instrument/*` and
  `tests/src/plugins/Vst3InstrumentIntegrationTest.cpp` were already in
  `tests/fork-sources.txt`; the inherited `tests/CMakeLists.txt` change is registered in
  `tests/upstream-modifications.txt`, and so are the two inherited files round 2 changes
  (`include/Instrument.h`, `src/tracks/InstrumentTrack.cpp`); the list ends with a newline.

## Self-check (round 2)

- **The reviewer's data-loss case is REAL and is fixed at its cause.** It was reproduced with
  numbers, not argued: `test-2-red.log`, **EXIT=1**, `Actual (...) : "0.5"` / `Expected (...) :
  "0.75"` - the load-time snapshot written over the edit. The cause was using
  `unavailableReason()` (a state that can now clear) as the proxy for "the file's XML is still
  the better record"; `Instrument::keepPlaceholderOnSave()` (`include/Instrument.h:264-271`)
  splits the two questions, and save asks both (`src/tracks/InstrumentTrack.cpp:1215-1216`).
- **A deterministic load / failure / recovery / edit / second-failure / save / reload
  regression exists.** `testARecoveredInstrumentKeepsItsEditsWhenAPrepareFailsAgain()`
  (`tests/src/plugins/Vst3InstrumentIntegrationTest.cpp:700-793`), seven phases tabulated
  above; it fails on the reverted product change (`test-6-red-reverted.log`, **EXIT=1**) and
  passes with it (`test-7-green-restored.log`, **EXIT=0**). No `QSKIP`, no sleep: the failures
  are the fixture's `VST3_TEST_INSTRUMENT_FAIL_PREPARE` value and the GUI path is entered by a
  direct `poll()` through the meta-object.
- **The original XML is still preserved while the instrument cannot be used.** Phase B of the
  same test asserts `preservedInstrument()` is non-null and the kept element still says
  0.5 right after the failed load; `MissingDevicesPreserveTest` (a device that never loads)
  still passes, so the placeholder write-back for a permanently missing device is unchanged.
- **The round-1 coverage is retained, not replaced.** `testAnEffectClassNamedAsAnInstrumentSaysWhyItIsUnavailable`
  and `testAFailedPrepareIsTheUnavailableReasonUntilItRecovers` are untouched and still pass in
  the full binary (`test-8-full-binary.log`, 23 passed); the round-1 red/green
  (`test-7-red-reverted.log` EXIT=2 -> `test-8-green-restored.log` EXIT=0) stands as recorded
  above. Their red/green proof applies to the reason itself, which round 2 does not change.
- **No collateral damage from the new question.** Only instruments whose reason clears can ever
  see a difference, and only in one direction: after they have worked, their own state is saved.
  Every other instrument inherits `!unavailableReason().isEmpty()`, i.e. exactly the previous
  condition. The family - 12 tests including both MissingDevices suites, the VST3 host/effect
  suites and `InstrumentLatencyPdcTest` - passes (`test-9-family.log`, EXIT=0), after a rebuild
  of `zene` and every target that includes `include/Instrument.h` (`build-5-green-restored.log`,
  EXIT=0).
- **Realtime/undo/commands.** `m_everPrepared` and the override are read and written on GUI
  threads only (constructor, `reprepare()`, `enableOutputBus()`, save); nothing was added to
  `processImpl()`, `play()` or the MIDI path. No control command and no undo state changed.
- **Gates and registration pass.** `gates-feature-check.log`, **GATES_EXIT=0**, all eight gates
  PASS with the two inherited-file registrations in place.

## Files changed

Round 1 (commits `b297ba0156`, `d7435a8bf9`, `93ce6a8ca1`):

- `plugins/Vst3Instrument/Vst3Instrument.h` - the reason declaration and `m_prepareFailed`.
- `plugins/Vst3Instrument/Vst3Instrument.cpp` - the reason and its three set/clear sites.
- `tests/src/plugins/Vst3InstrumentIntegrationTest.cpp` - `makeInstrumentFrom` and the two
  regression cases.
- `tests/CMakeLists.txt` - the effect-fixture bundle path and dependency for that target.
- `tests/upstream-modifications.txt` - the registration line for the CMake change.

Round 2 (this commit):

- `include/Instrument.h` - `Instrument::keepPlaceholderOnSave()`, defaulting to the previous
  condition.
- `src/tracks/InstrumentTrack.cpp` - save asks it beside `unavailableReason()`.
- `plugins/Vst3Instrument/Vst3Instrument.h` - the override declaration and `m_everPrepared`.
- `plugins/Vst3Instrument/Vst3Instrument.cpp` - the override, and `m_everPrepared` set by the
  three successful prepare sites.
- `tests/src/plugins/Vst3InstrumentIntegrationTest.cpp` - `testARecoveredInstrumentKeepsItsEditsWhenAPrepareFailsAgain`
  and its helpers (`makeSongTrack`, `firstInstrumentTrack`, `driveOneBlockAndPoll`,
  `savedParameterValue`).
- `tests/upstream-modifications.txt` - registration for the two inherited files above.
- `docs/qwen-fixes-2026-10/cluster-new-p17-199.md` - this report.
