FIXED

# cluster new-p15-291 - a restart requested during activation was cleared before the host could service it

Verdict: FIXED (REAL). `HostedPlugin::prepare()` cleared its pending-restart flag after it had already
called the plug-in's `activate()` and `start_processing()`, so a restart (and the audio-port rescan that
comes with one) asked for from either callback was erased in the call that raised it: the next poll found
nothing pending, no re-prepare happened, and the host kept the channel counts of the old layout. The flag is
now cleared immediately BEFORE `activate()`, after `release()` and after the deactivated rescan
(`rescanWhileInactive()`) that services a request raised from `deactivate()`, so a request made from the
activation callbacks survives to the next `prepare()` and a request made from `deactivate()` is still
consumed by the very prepare that deactivated the plug-in (no re-prepare loop).

## Evidence

| What | Where |
| --- | --- |
| The defect at the base commit | `git show HEAD:plugins/ClapEffect/ClapHostLifecycle.cpp`: `activate()` at line 98, `start_processing()` at 104, `impl.prepared = true;` at 111 and `impl.needsReprepare.store(false, std::memory_order_relaxed);` at 112 - the clear runs AFTER both callbacks |
| The rescan flags are read before activation, so a layout announced from `activate()` is not re-read either | same file, `rescanWhileInactive()` at 116-121 (`portsChanged.exchange(false)` / `paramsChanged.exchange(false)`) is called from `release()` time, before the buffers are sized from `impl.layout` |
| The two callbacks that raise the request, and what they set | `plugins/ClapEffect/ClapHostInternals.h:391-394` `requestRestart()` stores `needsReprepare`; `:426-431` `audioPortsRescan()` stores `portsChanged` **and** `needsReprepare`; `:411-417` `paramsRescan(CLAP_PARAM_RESCAN_ALL)` stores `paramsChanged` and `needsReprepare`. All `[thread-safe]` per CLAP |
| CLAP's contract: a restart may be delayed, not dropped | `plugins/CarlaBase/carla/source/includes/clap/host.h:24-27`: "Request the host to deactivate and then reactivate the plugin. The operation may be delayed by the host. [thread-safe]" |
| The only two consumers of the flag - both do nothing when it is false | `plugins/ClapEffect/ClapEffectControls.cpp:64-68` (`if (m_effect->needsReprepare() \|\| plugin->needsReprepare()) { plugin->clearNeedsReprepare(); m_effect->reprepare(); }`, the effect's 100 ms poll) and `plugins/ClapInstrument/ClapInstrument.cpp:412-416` (the instrument's poll) |
| What a missing re-prepare costs | `plugins/ClapEffect/ClapEffect.cpp:166` applies the new layout (`applyLayout()`) only inside `reprepare()`, and `plugins/ClapInstrument/ClapInstrument.cpp:216-241` re-applies the transport counts and emits `outputLayoutChanged()` only there |
| The defect was already recorded by a test that worked around it | `git show HEAD:tests/src/plugins/ClapInstrumentViewTest.cpp:197-206`: "prepare() clears the restart request from that callback, so this test drives the subsequent reprepare directly", followed by `QVERIFY(!instrument->clapPlugin()->needsReprepare());` - two hand-driven `reprepare()` calls instead of the product's poll. That is why the verdict is REAL and not ALREADY-FIXED: the behaviour was still broken at HEAD, and the suite encoded the broken behaviour |
| The fixture that already makes this request from `activate()` | `tests/data/clap-test-plugin/clap-test-instrument.c:482-494` `instrument_follow_layout()` calls `audio_ports->rescan(LIST)` and `host->request_restart()`, from `activate()` at `:705` |
| The fix | `plugins/ClapEffect/ClapHostLifecycle.cpp:98-103` (the moved clear, with its reason) and `:117-118` (the old tail, now without the store) |
| The regression tests | `tests/src/plugins/ClapHostTest.cpp:1049` `testARestartAskedForDuringActivationIsKept()` (host contract: the request survives, then the servicing prepare re-reads the layout); `tests/src/plugins/ClapInstrumentViewTest.cpp:198-217` (product path: `reprepare()` leaves the request pending, the instrument's own `poll()` services it and the view's "Audio output: 4 channel(s)" label follows) |
| The fixture switch the host test uses | `tests/data/clap-test-plugin/clap-test-gain.c:101-106` (the announced counts), `:644-664` `gain_announce_layout()` (`rescan(LIST)` + `request_restart()`, once per layout change), called from `activate()` at `:692`, initialised in `create_plugin` at `:958-961` |

## Test matrix

| Path | Covered by |
| --- | --- |
| Normal path: an activation that asks for nothing leaves nothing pending, and the layout is what was loaded | `ClapHostTest::testARestartAskedForDuringActivationIsKept()` first block: `!needsReprepare()`, `busLayout().inputs == 2`, `layoutRevision()` unchanged; the existing `ClapHostTest::testIdentity()` and `testParameterRescansRereadTheList()` still pass |
| Reconfiguration path (the bug): the plug-in changes its port layout and announces it from `activate()` | same case, second block: after `prepare()` the flag is TRUE (RED without the fix), the layout is still the old one (a port layout is re-read deactivated), the servicing `prepare()` moves `layoutRevision()`, `busLayout().inputs` becomes 3 (`main stereo` + `mono side-chain`), `hasSideChain` and `sideChainChannel == 2` follow, and the flag is false afterwards (the announcement is not re-raised: no loop) |
| Reconfiguration through the product, user-visible | `ClapInstrumentViewTest::outputChannelLabelFollowsLayoutReadOnReprepare()`: the fixture adds a second stereo output from `activate()`; `reprepare()` leaves the request pending, `QMetaObject::invokeMethod(instrument, "poll")` services it, `busLayout().outputs` becomes 4 and the view's label reads "4 channel"; `!needsReprepare()` afterwards |
| Deactivate-time request must NOT loop (the W6 path the old order served) | `ClapHostTest::testParameterRescansRereadTheList()`: `CLAP_TEST_GAIN_RESCAN=all` makes the plug-in rescan from `deactivate()`; that prepare consumes it in place and `!needsReprepare()` still holds - it passes unchanged, which is why the clear stayed between `rescanWhileInactive()` and `activate()` instead of moving to the top of `prepare()` |
| Failure path: a refused or failed prepare | `ClapHostTest::testANonFiniteSampleRateIsRefused()`: the invalid rate returns before the flag is touched, `!needsReprepare()`, and a good rate then prepares. An `activate()` that fails frees the buffers and returns false as before; the clear has already happened, so a request raised by a failing `activate()` is retried by the poll instead of being lost |
| Exhaustion | not applicable: one edge-triggered `std::atomic<bool>`, no queue, no retry budget, and the announcement is raised once per layout change (`clap-test-gain.c:654`) |
| Audio-thread constraints | `prepare()` is main-thread by contract (`plugins/ClapEffect/ClapHost.h:87-91`: "all lifetime and state calls happen on the main thread, while process() and the parameter setters are safe to call from the audio thread") and the moved statement is one relaxed atomic store. Nothing was added to `process()`, `runChunk()` or any per-period path: no allocation, lock, wait, log or Qt call |
| Supported platforms | nothing platform-specific: one `std::atomic<bool>` store in an existing function, a C11 fixture compiled from the pinned CLAP headers on every CLAP-enabled target, and Qt Test cases already built and run on Linux, MSVC and macOS jobs (`tests/plugin_compat_page.py:54-56` lists `ClapHostTest` and `ClapEffectIntegrationTest` for all three) |

## Test seam (inert in the product)

The fixture gained `CLAP_TEST_GAIN_RESTART_ON_ACTIVATE`: with it set, `gain_announce_layout()` announces a
port layout it has not announced before, from inside `activate()`, with the real
`clap_host_audio_ports_t::rescan(CLAP_AUDIO_PORTS_RESCAN_LIST)` and `clap_host_t::request_restart()`. It
needs `CLAP_TEST_GAIN_LAYOUT` to name the new layout, which the existing tests already drive. No product
class gained a test member, no `#ifdef` was added to `plugins/`, and the environment is read only by the
test module. The case uses no timer, sleep or thread: the poll whose timer would fire every 100 ms is
invoked directly, and the "announce once per layout" counter lives in the plug-in instance, so the sequence
is fixed by construction.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-291.r1/logs`. Builds ran from the
worktree root, `ctest` and the test binaries from `build/tests`, each with `QT_QPA_PLATFORM=offscreen`
(already set in the environment).

| Step | Command (all with `> <log> 2>&1; echo EXIT=$?`) | Exit |
| --- | --- | --- |
| RED build | `cmake --build build --target clap-test-gain ClapHostTest ClapInstrumentViewTest -j4` -> `build-1.log` | 0 |
| RED run (unmodified product code) | `ctest -R "ClapHostTest\|ClapInstrumentViewTest" --output-on-failure` -> `test-red-1.log` | 8 |
| RED failures | `ClapHostTest.cpp(1065)` `'plugin.needsReprepare()' returned FALSE`; `ClapInstrumentViewTest.cpp(206)` `'instrument->clapPlugin()->needsReprepare()' returned FALSE` - both with the message naming the bug | - |
| GREEN build (fix applied) | `cmake --build build --target clapeffect clap-test-gain ClapHostTest ClapInstrumentViewTest ClapEffectIntegrationTest -j4` -> `build-2.log` | 0 |
| GREEN run | `ctest -R "ClapHostTest\|ClapInstrumentViewTest\|ClapEffectIntegrationTest" --output-on-failure` -> `test-green-1.log` | 0 (3/3 passed) |
| GREEN, one case at a time | `./ClapHostTest testARestartAskedForDuringActivationIsKept` -> `test-host-case-green.log`; `./ClapInstrumentViewTest outputChannelLabelFollowsLayoutReadOnReprepare` -> `test-instrument-case-green.log` | 0, 0 (`Totals: 3 passed, 0 failed, 0 skipped` each) |
| Step 4b, write the patch | `git diff -- plugins/ClapEffect/ClapHostLifecycle.cpp > .../fix.patch` | 0 |
| Step 4b, revert the product change | `git apply -R .../fix.patch` | 0 |
| Step 4b, RED build | `cmake --build build --target ClapHostTest ClapInstrumentViewTest -j4` -> `build-7-without-fix.log` | 0 |
| Step 4b, RED per case | `./ClapHostTest testARestartAskedForDuringActivationIsKept` -> `test-host-case-red.log`: `FAIL! ... Loc: [../../tests/src/plugins/ClapHostTest.cpp(1065)]`, `Totals: 2 passed, 1 failed` | 1 |
| Step 4b, RED per case | `./ClapInstrumentViewTest outputChannelLabelFollowsLayoutReadOnReprepare` -> `test-instrument-case-red.log`: `FAIL! ... Loc: [../../tests/src/plugins/ClapInstrumentViewTest.cpp(206)]`, `Totals: 2 passed, 1 failed` | 1 |
| Step 4b, re-apply the fix | `git apply .../fix.patch` | 0 |
| Step 4b, GREEN build | `cmake --build build --target ClapHostTest ClapInstrumentViewTest -j4` -> `build-8-with-fix.log` | 0 |
| Step 4b, GREEN per case | the same two binaries -> `test-host-case-green-2.log`, `test-instrument-case-green-2.log` | 0, 0 (`Totals: 3 passed, 0 failed, 0 skipped` each) |
| The family after the fix | `cmake --build build --target ClapBusMapTest ClapNoteQueueTest ClapLoaderErrorTest -j4` -> `build-6-clap-rest.log`, then `ctest -R 'Clap' --output-on-failure` -> `test-family-2.log` | 0, 0 (9/9 passed) |
| Registration/gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> `feature-check-1.log`, `RESULT: PASS` (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity "no new item in your files", file-length "no new item in your files") | 0 |
| The other targets that compile the changed file (`plugins/ClapEffect/CMakeLists.txt:28`, `plugins/ClapInstrument/CMakeLists.txt:41`, `tests/CMakeLists.txt:6264,6333,6382,6437`) | `cmake --build build --target clapinstrument zene -j4` -> `build-9-clapinstrument-zene.log` (the plugin modules and the application; `clapeffect` and the four test targets were built above) | 0 |
| Completion check, before the commit | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p15-291` -> `submit-check-1.log`: `RESULT: FAIL - 5 item(s)` - all five were the pre-commit state (nothing committed, dirty tree, report missing, Self-check missing, tests not in a commit); the gates row already passed | 0 (script) / FAIL |
| Completion check, final | the same command -> `submit-check-2.log`: every row `PASS` (commits on the branch, working tree clean, report, tests added or changed, gates) and `RESULT: PASS - submit` | 0 |

`plugins/ClapEffect/ClapHostLifecycle.cpp` is a fork file and is already registered
(`tests/fork-sources.txt:1575`), so no registration file changed; the fixtures and test sources are already
in `tests/all-sources.txt`.

## Self-check

| ASK item | Answer |
| --- | --- |
| The regression test FAILS with the product change reverted and PASSES with it (exit codes) | Proven twice, per test, from the same binaries. Reverted (`git apply -R .../fix.patch`, exit 0): `./ClapHostTest testARestartAskedForDuringActivationIsKept` exit **1** and `./ClapInstrumentViewTest outputChannelLabelFollowsLayoutReadOnReprepare` exit **1**, each with `Totals: 2 passed, 1 failed` and the assertion that names the bug (`ClapHostTest.cpp(1065)`, `ClapInstrumentViewTest.cpp(206)`). With the fix re-applied (`git apply .../fix.patch`, exit 0): the same two commands exit **0** with `Totals: 3 passed, 0 failed, 0 skipped`. Logs: `test-host-case-red.log`, `test-instrument-case-red.log`, `test-host-case-green-2.log`, `test-instrument-case-green-2.log`; the ctest pair `test-red-1.log` (exit 8) / `test-with-fix-1.log` (exit 0) shows the same at suite level |
| The test is deterministic: no wall-clock timing, sleeps or races (name the seam) | No timer, sleep, thread or wall-clock value is read. The seam is the fixture switch `CLAP_TEST_GAIN_RESTART_ON_ACTIVATE` combined with the existing `CLAP_TEST_GAIN_LAYOUT`: the plug-in announces a changed layout from `activate()` and remembers the counts it announced (`clap-test-gain.c:654`), so the number of requests is fixed by construction. The instrument case calls the poll slot directly (`QMetaObject::invokeMethod(instrument.get(), "poll")`) instead of waiting for its 100 ms `QTimer`. The observed state is a flag, a `layoutRevision()` counter and the plug-in's own port counts - all set synchronously on the calling thread |
| The fix is at the cause and complete: every caller and sibling checked | The cause is one statement's position in `HostedPlugin::prepare()` (`ClapHostLifecycle.cpp:98-103`). Callers of `prepare()`: `ClapEffect` constructor (`ClapEffect.cpp:108`), `ClapEffect::reprepare()` (`:162`), `ClapInstrument` constructor (`:154-158`) and `ClapInstrument::reprepare()` (`:216-244`), plus `ClapHostTest`; all go through this one function, so both wrappers and both their polls (`ClapEffectControls.cpp:64`, `ClapInstrument.cpp:412`) now see the preserved flag. Siblings checked: `unload()` still clears every pending flag including this one (`ClapHost.cpp:333-341`); `rescanWhileInactive()` (`ClapHostLifecycle.cpp:121-125`) is unchanged and still consumes `portsChanged`/`paramsChanged`; the deactivate-time rescan path (`paramsRescan` -> `scanParams()` inside the same prepare) is unchanged and still leaves `!needsReprepare()` (`ClapHostTest::testParameterRescansRereadTheList()` passes), which is why the clear sits after `rescanWhileInactive()` rather than at the top of `prepare()` - a clear before `release()` would let a plug-in that rescans from `deactivate()` request a re-prepare on every poll. The VST3 lane has no equivalent erased request today (`Vst3ComponentHandler.h:106-108` only raises `kLatencyChanged`), see Other findings |
| No collateral damage: old projects and saved data, and no new limit | Nothing serialized changed: no `.mmp` node, no state layout, no parameter surface, no auto-save or undo path was touched (`saveState`/`loadSettings`/`saveSettings` are untouched, and `ClapEffectIntegrationTest::testStateRoundTripThroughMmp` plus `testAValueTheStateDoesNotCarryIsRestoredFromTheHost` pass in `test-green-1.log`). No limit or check was added or moved, so nothing can reject another caller. The one behaviour that changes is the intended one: a restart raised from `activate()`/`start_processing()` is now serviced by the next poll instead of being dropped. Undo and the control-command surface are untouched (no source under `src/core` changed, so the `ControlCommandsSnapshot` canary is unaffected) |
| If the verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or contract that shows it | Not applicable: the verdict is FIXED. The base commit still contained the late clear (`git show HEAD:plugins/ClapEffect/ClapHostLifecycle.cpp` line 112, after `impl.prepared = true;` at 111) and the suite encoded the wrong behaviour at `tests/src/plugins/ClapInstrumentViewTest.cpp:203` |

## Other findings

1. `ClapEffectControls::poll()` and `ClapInstrument::poll()` service at most one re-prepare per 100 ms tick.
   A plug-in that asked for a restart on *every* activation would therefore be re-prepared at the poll rate
   (bounded, not a loop inside one call). That shape predates this fix for deactivate-time requests and was
   left alone; the fixture deliberately announces once per layout change so the tests pin the intended case.
2. The VST3 lane clears its own wrapper flag the same way (`plugins/Vst3Effect/Vst3Effect.cpp:180`,
   `m_needsReprepare.store(false, ...)` after `HostedPlugin::prepare`). It is not a defect today because
   `Vst3ComponentHandler::restartComponent` only forwards `kLatencyChanged`
   (`plugins/Vst3Effect/Vst3ComponentHandler.h:106-108`) and `Vst3Effect::reprepare()` itself is what clears
   that flag, but if the VST3 host ever surfaces `kIoChanged`/`kParamValuesChanged` through it, the same
   erase would appear there. Not changed here: outside this cluster.
3. Unrelated to this bug, the CLAP fixture reads its switches with `getenv()` on every call, so a test that
   fails between `qputenv()` and `qunsetenv()` relies on `ClapHostTest::cleanup()`; the two new switches were
   added to that list (`tests/src/plugins/ClapHostTest.cpp:264-268`).
