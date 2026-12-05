FIXED

# cluster new-p10-490 — project files could give fixed interleaved plugins impossible port counts

## Verdict: REAL, fixed

`AudioPortsModel::loadSettings()` validated the `<pins inputs= outputs=>` counts a project
file carries only against the engine-wide buffer limit (`MaxChannelsPerAudioBuffer` = 128) and
then applied them with `setChannelCounts()`. A processor whose counts are fixed at compile time
(`AudioPorts<settings>` / `AudioPortsSettings`) was therefore given counts its buffers and its
router cannot represent.

Evidence that the counts are impossible for such a processor:

- `include/AudioPorts.h:648` and `include/AudioPorts.h:740` — the interleaved router's `send()`
  and `receive()` only exist for exactly two channels: `assert(m_ap->in().channelCount() == 2);`
  / `assert(m_ap->out().channelCount() == 2);`. `Q_ASSERT`/`assert` compile out of a release
  build, so the pre-fix binary routes 4/4 through a two-channel route.
- `include/AudioPorts.h:970`, `include/AudioPorts.h:974` — the direct-routing path asserts the
  same two-channel counts.
- `include/PluginAudioPorts.h:41` — `AccessBufferType` for a static-channel-count processor is
  `std::array<pointer, settings.inputs + settings.outputs>`; `updateBuffers()` fills it with
  `m_accessBuffer[channel] = ptr` for every channel of the counts it is handed
  (`include/PluginAudioPorts.h:110`, `include/PluginAudioPorts.h:188`). A file that names more
  channels than the settings declare has no slot to land in.
- `include/AudioPortsSettings.h` (`Validate<settings>`) — an interleaved processor can only be
  0 or 2 channels per side, so a "fixed interleaved plugin" is exactly the case a 4-in/4-out
  file entry breaks.

Pre-fix behaviour seen in this session (log `03-test-red.log`, `04-ctest-red.log`): a `<pins
inputs="4" outputs="4">` block loaded into the test's fixed 2x2 interleaved processor left
`in().channelCount() == 4` / `out().channelCount() == 4`, and the same file loaded into a fixed
4x4 planar processor left `in().channelCount() == 6`; a plain render of the 2x2 processor after
that load also changed the audio (`bus.right(0)` came out `0.5` instead of `-0.25`), which is the
"routing the plugin cannot process" the finding describes.

## The fix (smallest correct change at the cause)

The model now knows whether its counts are the owning processor's compile-time counts, and
`loadSettings()` refuses a file that names any other counts, exactly as it already refuses a
count above the engine's limit.

- `include/AudioPorts.h:304` — `AudioPorts<settings>` passes `settings.staticChannelCount()` to
  the model it builds: "these counts are my own compile-time counts".
- `include/AudioPortsModel.h:194-204` — the 4-argument constructor takes that flag
  (`bool countsAreFixed = false`); `include/AudioPortsModel.h:446-447` stores it.
- `include/AudioPortsModel.h:378-385`, `src/core/AudioPortsModel.cpp:519-525` —
  `AudioPortsModel::acceptsChannelCounts()`: every count is acceptable unless the counts are
  fixed, in which case only the counts the model was built with are.
- `src/core/AudioPortsModel.cpp:357-369` — `loadSettings()` adds that check to the existing
  range validation; a refused count is never applied and the matrices are not loaded either
  (`src/core/AudioPortsModel.cpp:376`, unchanged BUG-PINZERO guard).

Callers and siblings checked, and left consistent:

- Every `AudioPortsModel` construction in the tree: `src/core/AudioPortsModel.cpp:123` (the
  dynamic-counts constructor delegates, flag false), `include/AudioPorts.h:304` (fixed counts
  declare themselves), `tests/src/core/PatcherCommandsTest.cpp:135` and the test doubles
  (`using AudioPortsModel::AudioPortsModel;`) keep the default `false`, so they load exactly as
  before — `AudioPortsModelTest::loadSettingsIgnoresOutOfRangeChannelCounts` still requires a
  plain 2x2 model to accept 128 in / 2 out, and it passes.
- No other path takes counts from a file. `setChannelCounts()`/`setAllChannelCounts()` remain
  the *runtime declaration* path (a remote client's report in `src/core/RemotePlugin.cpp:732`
  and `:1255`, a hosted AudioUnit's bus in `plugins/AuEffect/AuEffect.cpp:93` and
  `plugins/AuInstrument/AuInstrument.cpp:99`); those calls state what the running plugin is, so
  they are deliberately not restricted here — refusing them would desynchronise the host from
  the client instead of protecting it.
- `setChannelCountIn()`/`setChannelCountOut()` have no callers outside the model itself, so no
  GUI spin box can set a fixed plugin's counts behind the loader's back.
- The whole `<pins>` block (counts, `track_channels`, both matrices) is ignored together when
  the counts are refused, the same treatment an out-of-range count already had.

No product file gained a new file-length or complexity violation: the complexity ratchet and
file-length ratchet both report "no new item in your files" (log
`27-feature-check-final.log`).

## Regression test (fails without the fix, passes with it)

`tests/src/core/PluginAudioPortsTest.cpp` (existing file for the area, already registered):

- `projectFileCannotChangeFixedPortCounts()` — line 588: 4 in / 4 out loaded into the fixed
  2x2 interleaved processor is refused; the counts, the default pins and the router stay usable.
- `projectFileCannotDropAFixedPortSide()` — line 613: a 0-in/2-out file cannot take a fixed
  2-in processor's inputs away.
- `projectFileCannotResizeAPlanarFixedProcessor()` — line 625: a 6-in/2-out file cannot resize
  the fixed 4x4 planar processor (whose access buffer holds exactly 4+4 pointers, asserted at
  compile time next to the settings).
- `refusedCountsLeaveTheRouterUsable()` — line 668: after a refused load the render path still
  passes the stereo pair through unchanged (pre-fix this same render returned the wrong value).
- `dynamicPortsStillTakeTheFilesCounts()` — line 641 and
  `projectFileCountsThatMatchTheFixedPortsStillLoad()` — line 653: the collateral-damage guards —
  a dynamic-counts processor still takes the file's 128/2, and a fixed processor still loads its
  own 2/2 file, pins and all.

Determinism: no wall-clock timing, sleeps, threads or ordering-dependent state. The test parses
a fixed XML string, loads it synchronously, and reads model counts/pins plus one synchronous
router pass on an owned bus. No skips were added (`0 skipped` in every run below).

## Commands and exit codes (all run in this session)

Reverse-patch proof (step 4b), on the product files only
(`include/AudioPorts.h include/AudioPortsModel.h src/core/AudioPortsModel.cpp`); `L` is
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-490.r1/logs`:

```
$ git diff -- include/AudioPorts.h include/AudioPortsModel.h src/core/AudioPortsModel.cpp > $L/fix.patch
EXIT_DIFF=0
$ git apply -R $L/fix.patch
EXIT_APPLY_REVERSE=0
$ cmake --build build --target PluginAudioPortsTest -j4 > $L/18-build-reversed-v2.log 2>&1
EXIT_REVERSED_V2_BUILD=0
$ cd build/tests && ctest -R "^PluginAudioPortsTest$" --output-on-failure > $L/19-ctest-reversed-v2.log 2>&1
EXIT_REVERSED_V2_CTEST=8
   -> 4 FAIL: projectFileCannotChangeFixedPortCounts, projectFileCannotDropAFixedPortSide,
      projectFileCannotResizeAPlanarFixedProcessor, refusedCountsLeaveTheRouterUsable
      Totals: 16 passed, 4 failed, 0 skipped
$ git apply $L/fix.patch
EXIT_APPLY_RESTORE=0
$ cmake --build build --target zene PluginAudioPortsTest AudioPortsModelTest AudioPortsTest RemotePluginAudioPortsTest -j4 > $L/20-build-restored-v2.log 2>&1
EXIT_RESTORED_V2_BUILD=0
$ cd build/tests && ctest -R "^PluginAudioPortsTest$" --output-on-failure > $L/21-ctest-restored-v2.log 2>&1
EXIT_RESTORED_V2_CTEST=0
```

The first RED run of the new test (before any product change) is in `03-test-red.log`
(`EXIT_RED_TEST=4`) and `04-ctest-red.log` (`EXIT_RED_CTEST=8`; that run also matched the
not-yet-built `RemotePluginAudioPortsTest`, which is why the recorded commands above use
`-R "^PluginAudioPortsTest$"`).

Family and collateral suites, with the fix in place:

```
$ cd build/tests && ctest -R "AudioPorts" --output-on-failure > $L/17-ctest-v2-family.log 2>&1
EXIT_V2_FAMILY=0
    AudioPortsModelTest, AudioPortsTest, PluginAudioPortsTest, RemotePluginAudioPortsTest — 4/4 passed
$ cd build/tests && ctest -R "AudioPorts|MixerPinnedStripsTest|LegacyVst2ProjectTest|PinConnectorTest|WidePinRoutingTest|WidePinRoutingGuiTest|AudioPluginTest|WideDiscreteBusTest|LegacyVst2ConversionTest|ControlPortsCommands|ControlWidePinRouting" --output-on-failure > $L/25-ctest-final-family.log 2>&1
EXIT_FINAL_FAMILY=0
    14/14 passed
```

Gates:

```
$ python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-490 > $L/27-feature-check-final.log 2>&1
EXIT_FEATURE_CHECK=0
  PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace / no-tautology /
        doc-figures / complexity / file-length     RESULT: PASS
```

`14-ctest-collateral.log`, `23-migration-pre-fix.log` and `26-migration-post-fix.log` came out at
several hundred MB each (repeated plugin stderr noise). After reading them, each was replaced by
an excerpt that keeps every result line — the `FAIL!` lines, the `Totals:` line, the pass/fail
summary and the `EXIT_…` code — with a note at the top saying so. The exit codes quoted here are
those recorded lines.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
   `git apply -R` of `logs/fix.patch` (product files only) → rebuild (`18-build-reversed-v2.log`,
   EXIT 0) → `ctest -R "^PluginAudioPortsTest$"` EXIT **8** with the four new tests failing
   (`19-ctest-reversed-v2.log`); `git apply` restores it → rebuild (`20-build-restored-v2.log`,
   EXIT 0) → the same command EXIT **0** (`21-ctest-restored-v2.log`).
2. **Deterministic.** The test builds its `<pins>` document from a constant string, loads it
   synchronously, and asserts model counts, pins and one synchronous router pass over an owned
   `TestBus`. No sleeps, no wall clock, no threads, no ordering dependence; `0 skipped`.
3. **Fix at the cause, callers and siblings consistent.** The refusal lives where the untrusted
   counts are parsed (`src/core/AudioPortsModel.cpp:357-369`), not in one caller. Every
   construction site of `AudioPortsModel` was checked (section "Callers and siblings" above);
   the runtime declaration path (`setChannelCounts`, a remote client's report, a hosted AU's
   bus) is deliberately untouched, and the other way into `loadSettings` — `saveSettings()`
   writes exactly the counts in effect, so a round trip always matches the settings.
4. **No collateral damage.** `AudioPortsModelTest` (plain models, including the existing
   "128 in / 2 out is still accepted" and "out-of-range counts keep existing pins" cases),
   `AudioPortsTest`, `RemotePluginAudioPortsTest`, `PluginAudioPortsTest`, plus the pin-connector,
   wide-bus, VST2-project-load, audio-plugin and control-command suites all pass with the fix
   (`17-…`, `25-…`). New-in-file ratchets are clean. No command, undo step, save format or
   snapshot changed (no file under `src/core/ControlCommands*` or
   `tools/mcp-zene-control/` was touched).
5. **ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable.** The verdict is FIXED, and the
   pre-fix runs above are the evidence it was not already fixed on this branch: the same test
   binary failed with EXIT 8 with the product patch reversed and passed with EXIT 0 once it was
   applied.
6. **Realtime.** Nothing added runs on the audio thread: the flag is set once at construction
   (`src/core/AudioPortsModel.cpp:131`), read only from `loadSettings()` on the control thread,
   and `AudioPorts<settings>` only changes one constructor argument. No allocation, lock, wait,
   I/O or signal was added on the render path.
7. **Unverified / environmental.** `PluginPortsMigrationTest` has four failures in this build
   tree (Mallets voice limit ×2, SWH Decimator classification, "malletsstk" render). They are
   **pre-existing and environmental**: the same four fail with the product change reverted
   (`23-migration-pre-fix.log`, EXIT 4) and with it applied (`26-migration-post-fix.log`,
   EXIT 4), the error text names missing plugin modules/fixtures (`(malletsstk)`, "SWH Decimator
   test fixture was not loaded"), and this build tree has no built plugin modules
   (`build/plugins/Stk/Mallets/` holds only a Makefile, `/usr/lib/ladspa/decimator_1202.so` is
   absent). Nothing in that file loads `<pins>` for a fixed-count processor.

## Other findings

- `tests/src/core/RemotePluginClientE2ETest.cpp` still contains `QSKIP` calls for the missing
  fake/real remote clients; not touched here (no skip was added by this fix).
- `PluginPortsMigrationTest` cannot pass in a tree where the plugin modules are not built; that
  is a build-tree prerequisite, not a product defect found by this job.
