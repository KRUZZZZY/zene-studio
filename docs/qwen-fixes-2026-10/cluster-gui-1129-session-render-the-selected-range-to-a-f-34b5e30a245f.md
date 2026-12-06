FIXED

# gui-1129 - Range render loses the sample source in its temporary child project

## Verdict: REAL, and not specific to ranges

Luna's finding says File-backed clips "remain external src references"; that is true, but the child can
resolve an absolute path. The reproduced cause is narrower: the child could not resolve a *relative*
`usersample:` source, because it was started without the parent's `--config`.

## Evidence

- `render.render` serialises the session to a temp project and renders it in a child process
  (`src/core/ControlCommandsProject.cpp:456-468`, `runCliRender` at :372-422). The child's command line comes from
  `controlRenderCliArguments` (`ControlCommandsProject.cpp:569`), which carried no `--config`.
- A sample imported from the working directory's `samples/` folder is stored as `src="usersample:<name>"`
  (`ControlCommandsClipImportFile.cpp:246-247`, `PathUtil::toShortestRelative`). `SampleClip::loadSettings`
  (`SampleClip.cpp:1094-1100`) resolves it with `PathUtil::toAbsolute`, i.e. against the **loaded config's**
  working directory (`PathUtil.cpp:35`), and on a miss only calls `collectError` and carries on: a clip with no
  audio, a file of the right length, all zeros.
- The parent GUI/harness is started with `--config <file>` (`tests/control_socket_harness.py:258`; `main.cpp:1275-1284`);
  the child read the default config, whose working directory is different.
- `ControlCommandsMasteringRun.cpp:221-237` (`configArgs`) already forwards the instance's `--config` for the
  mastering child, for exactly this reason; the render children never did.

### Reproduction (real binary, control socket, three renders each: whole, ticks 0-192, ticks 96-288)

Script `logs/repro2.py` (starts `build/zene`, imports a 2 s 440 Hz stereo WAV with `clip.import_file`, renders):

| source location | saved `src` | before fix peak | after fix peak |
|---|---|---|---|
| outside any known folder (`repro-1.log`) | absolute path | 16382 | - |
| system temp folder (embedded, `repro2-embedded.log`) | inline data | 16382 | - |
| the working directory's `samples/` (`repro2-usersample.log`) | `usersample:sine-440hz-2s-stereo.wav` | **0 / 0 / 0**, 0 nonzero | **16382 / 16382 / 16382**, 176320 / 150970 / 100756 nonzero (`repro3-usersample-fixed.log`) |

Frame counts are right in all cases (151040 / 75520 / 75520), as in the finding ("correctly sized but silent").

## Fix

`controlRenderChildConfigArgs()` (`ControlCommandsProject.cpp`, declared in `ControlExportPresetSupport.h`) returns
`-c <ConfigManager::configFile()>` (new inline accessor in `ConfigManager.h`, no behaviour). It is appended to every
render child command line:

- `controlRenderCliArguments` - `render.render` (whole and range) and the render queue (`RenderQueue.cpp:416`);
- `BounceInPlace::renderArguments` - bounce-in-place batch freeze (`BatchFreeze.cpp:331`) and `RenderQueueBounce.cpp:126`;
- `BounceInPlace.cpp` `runCliRender` - the synchronous bounce;
- `ControlCommandsRenderStems.cpp` `runCliStemExport` (`render.stems`) and `MixerBusFreeze.cpp` `runChild` (bus freeze), found
  in a later sweep of every `applicationFilePath()` launch in `src/` (`BounceInPlace`, `ControlCommandsProject`, `BatchFreeze`,
  `ControlCommandsMasteringRun`, `ControlCommandsRenderStems`, `MixerBusFreeze`, `RenderQueue`, `RenderQueueBounce`).
  Their argument lists are built in anonymous namespaces, so the new unit test does not reach them; they are the same
  one-line `arguments += controlRenderChildConfigArgs();`, and were built and run through their existing tests (below).

The mastering child already forwarded `-c` (unchanged). No control command added; no audio-thread code touched.
If no config file is known the argument list is exactly what it was.

## Regression test

`tests/src/core/RenderChildConfigTest.cpp` (new, registered in `tests/CMakeLists.txt`, `fork-sources.txt`,
`all-sources.txt`): loads a config file, then asserts `-c <that file>` is on the command line of a whole render, a
range render and a bounce render. No child process, no timing. It uses only API present on the base
(`ConfigManager::loadConfigFile`, `controlRenderCliArguments`, `BounceInPlace::renderArguments`), so the RED run builds
and fails on its assertions.

## Commands (EXIT codes copied from the logs)

- 4b / RED: `git diff -- include/ConfigManager.h include/ControlExportPresetSupport.h src/core/BounceInPlace.cpp src/core/ControlCommandsProject.cpp > logs/fix.patch`; `git apply -R logs/fix.patch` EXIT=0
  - `cmake --build build --target RenderChildConfigTest -j4 > logs/build-red.log` EXIT=0
  - `cd build/tests && ctest -R RenderChildConfigTest --output-on-failure > logs/test-red.log` **EXIT=8** (3 failed: `aWholeProjectRenderCarriesTheInstanceConfig` :82, `aRangeRenderCarriesTheInstanceConfig` :89, `aBounceRenderCarriesTheInstanceConfig` :100; actual `""`, expected the config path)
- GREEN: `git apply logs/fix.patch` EXIT=0
  - `cmake --build build --target RenderChildConfigTest zene ControlRenderOutputPathTest -j4 > logs/build-green.log` EXIT=0; 26 further render/bounce/freeze C++ test targets built (`logs/build-green2.log`) EXIT=0
  - `cd build/tests && ctest -R "RenderChildConfig|ControlRender|Bounce|RenderQueue|BatchFreeze" --output-on-failure > logs/test-green.log` EXIT=8: 14 run, 13 passed incl. RenderChildConfigTest, BounceInPlaceTest, ControlBounceRenderTest, ControlRenderJobTest, BatchFreezeTest, ControlRenderPresets (range render frames), ControlRenderSections; 1 failed: ControlRenderSurround (below).
- End-to-end after fix: `QT_QPA_PLATFORM=offscreen python3 logs/repro2.py usersample build/zene > logs/repro3-usersample-fixed.log` EXIT=0 (peaks above).
- Gates: `python3 .../feature_check.py <worktree> > logs/gates-3.log` EXIT=0, table: fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS, complexity PASS, file-length PASS. (`gates-1.log`/`gates-2.log` were FAIL before the new test file was listed in sorted order and `git add`ed.)

## Not verified / known

- `ControlRenderSurround` fails in the GREEN run on its CLI-refusal text checks (`--channels takes`, `--channels surround is for`), which
  run `zene render ... --channels 9.1` directly, not through any command line built by this change. It is the failure
  documented as pre-existing in `docs/qwen-fixes-2026-10/cluster-new-p14-113.md:51` and `cluster-new-p10-259.md:263`. I did not run it against a
  baseline binary.
- The GUI menu itself (Navigate > Range > Render Selection) was not driven; it only calls `render.render` (`src/gui/RenderRangeMenu.cpp:104`),
  and no GUI file changed.
- Windows/macOS: the `-c <path>` argument is a plain `QStringList` entry passed to `QProcess`; not built there.
- Race/realtime reasoning: the helper reads a QString member on the control thread, before the child is started; nothing on the audio thread.

- Sibling commit build/run: `cmake --build build --target zene RenderChildConfigTest MixerBusFreezeTest BounceInPlaceTest BatchFreezeTest ControlBounceRenderTest RenderQueueFreezeRefusalTest -j4` EXIT=0; `ctest -R "RenderChildConfig|MixerBusFreeze|BounceInPlace|BatchFreeze|ControlBounce|RenderQueue|RenderJobQueue|ControlRenderJob|ControlRenderSections|ControlRenderPresets"` EXIT=0, 12/12 passed; `ctest -R Stem` EXIT=0, 17 run, 15 passed, 2 skipped by their own logic (ControlStemCommands, StemQualityBench), 0 failed. Logs are in `delegate/01-deepseek/logs/` (`build-sib.log`, `test-sib.log`, `test-stem.log`) because `logs/` was read-only for the delegate.

## Self-check

- **Fails reverted, passes with the fix:** RED `ctest -R RenderChildConfigTest` EXIT=8 (3 QCOMPARE failures, `logs/test-red.log`) with the four original product files reversed by `git apply -R logs/fix.patch` (build EXIT=0, so it fails on behaviour, not on a missing symbol); GREEN after `git apply logs/fix.patch` EXIT=0 for RenderChildConfigTest (`logs/test-green.log`, `Passed`). The Stems/MixerBusFreeze one-liners came after the RED/GREEN run; they are not covered by that test (see Fix).
- **Deterministic:** the test only builds command-line lists and compares them to a config path it loaded from a `QTemporaryDir`; no child process, sleeps, clocks or threads. The seam is `ConfigManager::loadConfigFile(path)` plus the pure argument builders.
- **Cause and completeness:** cause is the child starting without the parent's config (reproduced: `repro2-usersample.log` peak 0, `repro3-usersample-fixed.log` peak 16382). Every `applicationFilePath()` child launch in `src/` was listed (Fix section): render.render/render.sections (via render.render) and the render queue through `controlRenderCliArguments`, bounce-in-place/batch freeze/queue-bounce through `renderArguments` and `runCliRender`, render.stems, bus freeze; the mastering child already forwarded `-c` (`ControlCommandsMasteringRun.cpp:226`). Not changed: `ControlCommandsProjectMmpzGit.cpp:144` only exports the binary path to an external git tool (see Other findings).
- **No collateral damage:** project files and their loading are untouched. The only change is one extra `-c <config>` pair on the child command line, which `main.cpp:1275-1284` already accepts, and with no config file known the list is unchanged. Parent started with the default config now passes the default path, which the child would have read anyway. No limit or check added.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable, the verdict is FIXED.
- **Sibling commands** in the files changed (render.convert, render.queue_add, render.queue_bounce, render.queue_cancel, render.queue_clear, render.queue_list, render.queue_report, render.realtime, render.render, render.sections, render.stems): render.render fixed; render.sections invokes render.render per section (`ControlCommandsRenderSections.cpp:12-18`) so it is fixed with it; render.queue_add and render.queue_bounce start `RenderQueue.cpp:416` / `RenderQueueBounce.cpp:126`, which use `controlRenderCliArguments` and `BounceInPlace::renderArguments`, both fixed; render.stems fixed (`runCliStemExport`); render.convert converts audio FILES to another format (`ProjectToolsTest.cpp:150`: tone.wav to flac), carries no session and so no `usersample:` source; render.queue_cancel/clear/list/report act on queue state; render.realtime is not among the `applicationFilePath()` launches in `src/` listed above, so it starts no render child (I did not read its source beyond that search).

## Other findings

- `ControlCommandsMasteringRun.cpp:226` `configArgs()` parses `QCoreApplication::arguments()` while the new helper reads the loaded config
  path; the two could be unified. Left alone.

Delegation: Haiku wrote and ran the reproduction scripts (five starts in all), ran the RED/GREEN builds and ctest, and re-ran the end-to-end repro after the fix; I verified each result in the logs.
