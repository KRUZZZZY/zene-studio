FALSE-POSITIVE

# Cluster new-p14-367: a standalone `.so` is not a VST3 module this host can open

**Verdict:** FALSE-POSITIVE. The finding says the directory scan "ignores standalone `.so` modules"
and that such a module "is silently omitted from the plug-in browser", and proposes either adding
`.so` files to the module list or deleting the filter. Adding them cannot surface a plug-in: every
module this host opens goes through `VST3::Hosting::Module::create()`, and on this platform the
pinned SDK's loader refuses anything that is not a bundle **directory** (E5), so `vst3::listClasses()`
returns an empty class list for a bare `.so` (E6, run). The class's own contract is "discovers
`*.vst3` bundles" (E2), and its file dialog extension is `vst3` (E2). Nothing loadable is hidden.

The `*.so` glob at `Vst3SubPluginFeatures.cpp:72` is real, but it is **inert**: both push sites
require `.vst3` (`:76`, `:81`), so a `.so` entry is listed by `QDir` and dropped in the loop. Deleting
it changes no observable behaviour (E1) and therefore cannot carry the RED/GREEN test the definition
of done requires, which is why this verdict changes no product code and no test.

**Product change:** none. This report is the only file in the commit.

## Evidence

| # | Claim | Source | What it shows |
|---|---|---|---|
| E1 | The scan lists `.so` entries and drops them | `plugins/Vst3Effect/Vst3SubPluginFeatures.cpp:71-85` | `entryInfoList({ "*.vst3", "*.so" }, Dirs\|Files)` at `:71-73`; then `if (entry.isDir() && ...endsWith(".vst3"))` at `:76` and `if (entry.isFile() && ...endsWith(".vst3"))` at `:81`. A `.so` entry passes neither test. The code is exactly where the finding points, at the same lines. |
| E2 | The documented contract is bundles only | `plugins/Vst3Effect/Vst3SubPluginFeatures.h:35-38`; `Vst3SubPluginFeatures.cpp:60-63` | "Discovers \*.vst3 bundles below the configured VST directory and lists every audio class inside them as a sub-plugin key." `additionalFileExtensions()` (the drag-and-drop / file-dialog extension) is `vst3`. No standalone library is part of the contract. |
| E3 | The design note says the same | `docs/INSTRUMENT-HOSTING-SPEC.md:276-277` | "`collectModules()` walks `ConfigManager::inst()->vstDir()` to depth 4, accepting `*.vst3` directories and files, and recursing". |
| E4 | Every load of a key's `file` goes through the SDK loader | `plugins/Vst3Effect/Vst3Host.cpp:190-193` and `:263-268` | `listClasses()` and `HostedPlugin::load()` both call `VST3::Hosting::Module::create(modulePath, errorText)` with the string discovery stores in the key's `file` attribute (`Vst3SubPluginFeatures.cpp:112-116`). There is no second, bundle-resolving path. |
| E5 | That loader requires a directory on this platform | `build/vst3sdk/public.sdk/source/vst/hosting/module_linux.cpp:129-133`, `:157-162` | `LinuxModule::getSOPath()` starts with `Path modulePath{inPath}; if (!filesystem::is_directory(modulePath)) return {};`, and `load()` then sets `<path> is not a module directory.` The file is not vendored: it is the pinned MIT checkout named by `cmake/modules/Vst3Sdk.cmake:28-29` (tag `v3.8.1_build_84`), compiled into `lmms_vst3_sdk` (`cmake/modules/Vst3Sdk.cmake:121-126`) and linked by the plug-in (`plugins/Vst3Effect/CMakeLists.txt:50`). |
| E6 | Executed: the same `.so` loads through its bundle and is refused as a bare file | `logs/probe-1.log`, `logs/probe-1-build.log`, source `logs/vst3-bare-so-probe.cpp` | A probe linked against this tree's own `liblmms_vst3_sdk.a` calls `Module::create()` on (a) `build/tests/data/vst3-test-effect/vst3-test-effect.vst3` → module, 2 audio classes; (b) `.../Contents/x86_64-linux/vst3-test-effect.so` → `nullptr`, error `... is not a module directory.` `SUMMARY: 1 path(s) loaded, 1 refused`, RUN_EXIT=0 (the probe exits 0 only for exactly that pair). |
| E7 | The platform where a standalone module file *is* valid is already handled | `build/vst3sdk/public.sdk/source/vst/hosting/module_win32.cpp:196-214`; `Vst3SubPluginFeatures.cpp:81-84` | On Windows a non-directory path goes to `loadAsDll()`, i.e. a `.vst3` DLL file is a legal module — and discovery already pushes `.vst3` **files** (`:81-84`). The one form that is loadable as a bare file is not hidden; the form that cannot be loaded (a bare `.so`) is not offered. |
| E8 | Consequence: the proposed fix cannot change the browser | E4, E5, E6 | If `collectModules()` pushed a `.so` path, `listClasses()` would call `Module::create()` on a non-directory (E5), get `nullptr`, and return an empty vector (E6); `listSubPluginKeys()` would add zero keys for it. The plug-in browser and the control-surface catalogue (`src/core/ControlDeviceVst3.cpp:89-121`, which mirrors those keys) would show exactly the rows they show today. |

## Test matrix

| Case | Input | Result | Evidence |
|---|---|---|---|
| Normal path | real `.vst3` bundle from this build tree, opened by the tree's `lmms_vst3_sdk` | Module loads, 2 audio classes enumerated (`AGain Sample Accurate`, `Advanced Tutorial`) | `logs/probe-1.log`, E6 |
| Failure path (the finding's case) | the same plug-in's shared object as a bare file path | `Module::create()` → `nullptr`, `is not a module directory`; zero classes, so zero browser rows | `logs/probe-1.log`, E5, E6 |
| Exhaustion | scan depth cap `MaxScanDepth = 4` (`Vst3SubPluginFeatures.cpp:41`, `:67`) and `removeDuplicates()` (`:100`) | Unchanged: no product code touched. Depth and de-duplication are orthogonal to the module filter. | E1 |
| Reconfiguration | `pluginpaths::searchDirs(Format::Vst3)` is evaluated per call (`Vst3SubPluginFeatures.cpp:99`, `src/core/PluginPaths.cpp:98-111`), so a changed `vst3dirs` is picked up on the next scan | Unchanged: no product code touched | E1 |
| Audio thread | `collectModules()` / `listSubPluginKeys()` run from the GUI/browser and control-catalogue paths and allocate by contract (`Vst3Host.h:72` "GUI thread, allocates") | Nothing added to any audio path: no product code changed | E1, E4 |
| Supported platforms | Linux (E5, E6); Windows (E7: a `.vst3` DLL file is legal and discovery already scans `.vst3` files); macOS (`build/vst3sdk/public.sdk/source/vst/hosting/module_mac.mm:152-171` opens the path as a CFBundle, `:113`; the bundle's library carries no `.so` name, `tests/data/vst3-test-effect/CMakeLists.txt:109-113`) | Windows: the standalone-file form that the loader does accept is already scanned (E7). Linux: a bare `.so` is not a module (E5, E6). macOS: the module is a bundle, and no module inside it is named `.so`. The finding's wording is platform-independent, but it is wrong on the one platform that has `.so` files. | E5, E6, E7 |

## Why neither proposed fix can be shipped here

1. **"Add eligible `.so` files to the module list."** Proven ineffective by E5/E6: the loader refuses
   a non-directory before it looks at the file at all. It would also add a `dlopen` attempt per
   stray `.so` in every scanned folder if the loader's contract ever changed underneath us.
2. **"Remove the misleading filter."** True as hygiene — E1 shows the glob's only effect is that
   `QDir` stats `.so` entries — but unobservable: no input makes the browser differ before and after
   the deletion. The definition of done requires a test that fails without the change and passes
   with it; no such test can exist for a change with no behaviour. A patch with a test that passes
   both ways is a wrong test, so this lane does not touch product code. The cleanup is listed under
   Other findings as a follow-up instead.

What would be a real feature (not this finding's bug fix): supporting bare `.so` modules requires
either patching the pinned, non-vendored SDK loader or a host-side shim that resolves a bare
library to a bundle layout, in both the VST3 and CLAP hosts (the CLAP twin has the same shape,
`plugins/ClapEffect/ClapSubPluginFeatures.cpp:67-84`, and `docs/bunny-fixes-2026-10-05/plugins/batch-04.md`
already classified the neighbouring bundle question as a design change for this reason).

## Commands run (with EXIT codes, copied from the log folder)

| # | Command | Exit | Log |
|---|---|---|---|
| 1 | `cmake --build build --target vst3-test-effect -j4 > logs/build-1.log 2>&1; echo EXIT=$?` | 0 | `logs/build-1.log` |
| 2 | `g++ -std=c++20 -I build/vst3sdk logs/vst3-bare-so-probe.cpp build/plugins/Vst3Effect/liblmms_vst3_sdk.a -ldl -lpthread -o logs/vst3-bare-so-probe > logs/probe-1-build.log 2>&1; echo BUILD_EXIT=$?` | 0 | `logs/probe-1-build.log` |
| 3 | `logs/vst3-bare-so-probe build/tests/data/vst3-test-effect/vst3-test-effect.vst3 build/tests/data/vst3-test-effect/vst3-test-effect.vst3/Contents/x86_64-linux/vst3-test-effect.so > logs/probe-1.log 2>&1; echo RUN_EXIT=$?` | 0 | `logs/probe-1.log` |
| 4 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check-2.log 2>&1` | 0 (RESULT: PASS, 8/8 rows: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) | `logs/feature-check-2.log`; the same table with 0 changed files is `logs/feature-check-1.log` |
| 5 | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-367 > logs/submit-check-N.log 2>&1` | 0 (`RESULT: PASS - submit`, no FAIL row; the five ASK items are answered in Self-check below) | `logs/submit-check-*.log` - one file per run, each PASS |

Command 2 failed once first (`BUILD_EXIT=1`) because my probe source had `*/` inside a block
comment; the comment was fixed and the successful build overwrote that log. No product code was
involved.

## Self-check

`submit_check.py <worktree> new-p14-367` reports `RESULT: PASS - submit`, EXIT=0, with no FAIL row on
every run (`logs/submit-check-*.log`); the rows below answer its five ASK items in order.

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   Not applicable: the verdict is FALSE-POSITIVE and no product file changed (`git show --stat` on
   the commit lists only this report), so there is no patch to revert. E6 is the executed evidence
   instead: the real plug-in's `.so` loads through its bundle and is refused as a bare file, RUN_EXIT=0.
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** No test was added. The
   probe (E6) is a single-process, single-threaded call of `Module::create()` on two fixed paths; no
   timing, sleeps, threads or races are involved.
3. **"The fix is at the cause and complete: every caller and sibling checked."** No fix. The callers
   and siblings were checked to decide the verdict: `listSubPluginKeys()`'s callers are the plug-in
   browser and the control catalogues (`src/core/ControlDeviceVst3.cpp:89-121`,
   `src/core/ControlDeviceClap.cpp:94-101`, `ControlDeviceAu.cpp:59-65`, `ControlDeviceVst2.cpp:73-79`,
   `LegacyVst2Conversion.cpp:129-134`), all of which read the same `file`/`class` key attributes; the
   VST3 instrument twin uses the same class with `Plugin::Type::Instrument`
   (`plugins/Vst3Instrument/Vst3Instrument.cpp:66`); the CLAP host's discovery has the same
   bundle-directory shape (`plugins/ClapEffect/ClapSubPluginFeatures.cpp:67-84`); both load entries
   converge on the one SDK loader (E4).
4. **"No collateral damage: old projects and saved data still load as before, and no limit or check
   was added that hits other callers."** No product or data-path change, so saved projects (which
   store `file`+`class` per VST3 device, `Vst3SubPluginFeatures.cpp:112-116`) are untouched.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
   contract that shows it."** `plugins/Vst3Effect/Vst3SubPluginFeatures.h:35-38` states the bundle-only
   contract; `plugins/Vst3Effect/Vst3Host.cpp`'s two load entries (`:190-193`, `:263-268`) and the pinned SDK's
   `module_linux.cpp:129-133` show that a bare `.so` is not openable, and `logs/probe-1.log` shows it
   running. E1-E8.

## Other findings (not fixed here)

1. **The inert `*.so` glob is worth deleting as hygiene, with no behaviour to test.**
   `plugins/Vst3Effect/Vst3SubPluginFeatures.cpp:72` can drop `QStringLiteral("*.so")`: nothing
   downstream reads it (E1). It should carry a comment naming the loader contract (`module_linux.cpp`
   accepts only a bundle directory), so the next reader does not re-open this finding. It is
   deliberately not in this commit: a fix with no observable behaviour cannot satisfy the RED/GREEN
   requirement, and a FALSE-POSITIVE must leave `src/`, `include/` and `plugins/` untouched.
2. **`listSubPluginKeys()` discards the reason a VST3 module failed to open.**
   `plugins/Vst3Effect/Vst3SubPluginFeatures.cpp:105-106` passes a `QString error` to
   `vst3::listClasses()` and never reads it, so a corrupt bundle or a missing dependency is a silent
   empty class list. The CLAP twin was repaired for exactly this (cluster 4700,
   `docs/bunny-fixes-2026-10-05/plugins/batch-04.md`). Different finding, different cluster; noted
   here only because this lane read the same loop.
3. **`QDir` is asked to stat `.so` entries it will discard** — a trivial per-scan cost, fixed by
   Other findings #1. No user-visible effect.
