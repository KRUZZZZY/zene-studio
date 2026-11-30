FALSE-POSITIVE

new-p23-44: FALSE-POSITIVE

# Cluster new-p23-44: "CLAP module path existence check accepts a directory"

## Verdict

`src/core/ControlDeviceClap.cpp:170` is an existence gate, not a file-type gate, and that is
correct: in this product a directory IS a legal CLAP module path. CLAP ships macOS modules as
`.clap` bundle directories, the CLAP scan deliberately enumerates them, and the loader resolves a
bundle directory to its `Contents/MacOS` binary. The finding's proposed fix —
`QFileInfo(entry.file).isFile()` — would refuse every bundle that cluster 5543 made loadable, so
applying it would be the regression, not the fix. No product code was changed.

The line number in the finding is current: line 170 is exactly `if (!QFileInfo::exists(entry.file))`.

## Evidence (file:line, read this session)

- The check under review: `src/core/ControlDeviceClap.cpp:167-175`. Its own comment states the
  purpose: "A catalogue entry can outlive the module it named (a plug-in uninstalled while the
  product runs). Refuse it here, typed, rather than let the host fail with a message about a
  library it could not open." That is a question about the module LOCATION still being there —
  which `QFileInfo::exists` answers for both a module file and a bundle directory.
- The scan lists directories as modules on purpose:
  `plugins/ClapEffect/ClapSubPluginFeatures.cpp:73-80` —
  `entryInfoList({"*.clap"}, QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot)`, with the comment
  "CLAP modules are shared libraries with a .clap extension; some packages ship them as a directory
  bundle with the same extension."
- That path becomes the catalogue entry's `file`: `ClapSubPluginFeatures.cpp:106` scans each path,
  `:120` stores it as the key's `file`, and `src/core/ControlDeviceClap.cpp:119` copies it into
  `ControlDeviceEntry::file`. So for a bundle, `entry.file` is the bundle directory.
- The loader accepts a directory: `plugins/ClapEffect/ClapLoader.cpp:59-66` `moduleBinaryPath()` —
  "A CLAP bundle's module lives inside Contents/MacOS; ordinary file paths pass through unchanged"
  — and `:233-244` `open()` calls it before `openPlatform`. Both the scan
  (`plugins/ClapEffect/ClapHostLifecycle.cpp:132-146`, `loader::load`) and the instance path
  (`plugins/ClapEffect/ClapHost.cpp:206`, `loader::load`) use it, so scan and load agree.
- An existing test proves the directory form loads: `tests/src/plugins/ClapLoaderErrorTest.cpp:255-268`
  builds `Fixture.clap/Contents/MacOS/Fixture.clap` and asserts
  `plugin.load(bundle, ...)` succeeds with the DIRECTORY as the module path. It passes here
  (EXIT=0, see the command table): the directory is a module, not a masquerade.
- This is a deliberate, accepted contract: commit `b7146f4aea`
  "fix(clap): load modules from bundle directories (cluster 5543)" added `moduleBinaryPath` to
  `ClapLoader.cpp` and the bundle test to `ClapLoaderErrorTest.cpp` (2 files, +29/-1, seen with
  `git show --stat b7146f4aea`).
- A directory that is NOT a bundle cannot reach a catalogue entry: `listSubPluginKeys` only emits
  keys for modules `listClasses` opened (`ClapSubPluginFeatures.cpp:106-124`), and a non-bundle
  directory fails `loader::load` with `Code::LibraryUnavailable` (`ClapLoader.cpp:238-242`), so it
  contributes no class. If a stale entry names a broken bundle, the host refuses it typed and the
  command surfaces that: `src/core/ControlCommandsPlugin.cpp:227` returns the module error, and
  `:234-242` returns `ControlErrorKind::Refused` with the host's reason. "Fails later in the host"
  is therefore still a typed error, not a silent success.
- Every caller of the function was checked and keeps the same behaviour:
  `src/core/ControlDeviceHosted.cpp:170-174` (format dispatch for `plugin.list`/`plugin.load`),
  `src/core/PluginOrganiser.cpp:60` (organiser key rebuild), and
  `src/core/ControlCommandsPlugin.cpp:227` (the effect and instrument load paths).

## Why the suggested fix would cause collateral damage

`QFileInfo::isFile()` is false for a directory, so changing line 170 to require `isFile()` would
return `NotFound` for every `.clap` bundle the scan offered. `plugin.list` would keep listing such
a device and `plugin.load` could never load it — a catalogue entry that is refused by construction
— and cluster 5543's accepted bundle support would be reverted at the control layer. That is
behaviour outside this finding's bug, which the definition of done (item 4) forbids.

## Commands and exit codes (this session)

All build and test output went to
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-44.r1/logs/`.

| Command | Log | EXIT |
| --- | --- | --- |
| `cmake --build /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-44/build --target ClapLoaderErrorTest -j4` | `logs/build-1.log` ("Built target ClapLoaderErrorTest") | 0 |
| `cd build/tests && ctest -R ClapLoaderErrorTest --output-on-failure` | `logs/test-1.log` ("100% tests passed out of 1") | 0 |
| `cd build/tests && ./ClapLoaderErrorTest testBundleDirectoryLoadsItsContentsBinary` | `logs/test-2.log` ("Totals: 3 passed, 0 failed, 0 skipped") | 0 |
| `cmake --build .../build --target ControlHostedDeviceCatalogueTest -j4` | `logs/build-2.log` ("Built target ControlHostedDeviceCatalogueTest") | 0 |
| `cd build/tests && ctest -R ControlHostedDeviceCatalogueTest --output-on-failure` | `logs/test-3.log` ("100% tests passed out of 1") | 0 |

There is no product change, so there is no RED/GREEN patch reversal (step 4b) and no regression
test to add: the verdict is not-real. What was run instead is the existing executable proof of the
contract — a directory module path loads, and the CLAP catalogue tests stay green.

## Gates

| Command | Result |
| --- | --- |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-44 > .../logs/gate-1.log 2>&1; echo EXIT=$?` | EXIT=0. `RESULT: PASS`. Every row PASS: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity ("no new item in your files"), file-length ("no new item in your files"). One changed file (this report). |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py .../kads-new-p23-44 new-p23-44 > .../logs/submit-1.log 2>&1; echo EXIT=$?` | EXIT=0. `RESULT: PASS - submit`. PASS on commits on the branch, working tree clean, report, tests added or changed (claim-only closure), gates (feature_check.py). No FAIL. Five ASK items, answered in the Self-check below. |

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  Not applicable: the verdict is FALSE-POSITIVE and no product file changed, so there is no patch to
  reverse. The evidence is the opposite way round: the existing test that a directory module path
  loads passes today (`logs/test-2.log`, EXIT=0). A regression test asserting that a directory is
  refused would have to fail against this product, because the directory form is the documented
  bundle contract.
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values
  it uses).** Not applicable: I added no test. The tests I ran are the existing
  `ClapLoaderErrorTest` and `ControlHostedDeviceCatalogueTest`; the bundle case
  (`testBundleDirectoryLoadsItsContentsBinary`) uses a `QTemporaryDir` and a copied fixture, with
  no timing, sleep or race, and it passed in 8 ms.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked
  and stays consistent.** There is no fix. Callers checked: `ControlDeviceHosted.cpp:170-174`,
  `PluginOrganiser.cpp:60`, `ControlCommandsPlugin.cpp:227` — all reach the same function and all
  are unaffected because the function is unchanged. Siblings checked:
  `src/core/ControlDeviceVst3.cpp:165` and `src/core/ControlDeviceVst2.cpp:125` use the same
  `QFileInfo::exists` gate; VST3 lists `.vst3` DIRECTORIES too
  (`plugins/Vst3Effect/Vst3SubPluginFeatures.cpp:71-80`), so the same `isFile()` change would be
  wrong there as well. None was changed, so the family stays consistent.
- **No collateral damage: old projects and saved data still load as before, and any limit or check
  you added does not hit other callers that legitimately exceed it.** No product, schema or test
  file changed; the commit touches only this report. The proposed check was the collateral-damage
  risk and was not added.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
  contract that shows it.** The contract: `plugins/ClapEffect/ClapSubPluginFeatures.cpp:73-80`
  (bundles are enumerated), `plugins/ClapEffect/ClapLoader.cpp:59-66` and `:233-244` (a directory
  resolves to its binary), `tests/src/plugins/ClapLoaderErrorTest.cpp:255-268` (a directory loads,
  passing), commit `b7146f4aea` (cluster 5543 made this the contract). The check itself:
  `src/core/ControlDeviceClap.cpp:167-175`.

## Other findings

- The same `QFileInfo::exists` gate is in two siblings, and neither should be changed either:
  `src/core/ControlDeviceVst3.cpp:165` (VST3 `.vst3` modules are bundle directories, see
  `plugins/Vst3Effect/Vst3SubPluginFeatures.cpp:71-80`) and `src/core/ControlDeviceVst2.cpp:125`.
  A future finding proposing `isFile()` there should be closed the same way.
- Observation, no defect: for a stale entry whose bundle directory still exists but whose inner
  binary was deleted, the existence gate passes and the host refuses typed
  (`loader::Code::LibraryUnavailable` → `ControlErrorKind::Refused`). Resolving the bundle binary in
  the control layer would duplicate `moduleBinaryPath` from `ClapLoader.cpp`; the current boundary
  (existence in the control layer, loadability in the host) is coherent.
