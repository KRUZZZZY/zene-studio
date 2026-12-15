FIXED

# Cluster new-p10-444 — Extreme editor scales can produce invalid resize dimensions

Verdict: **FIXED**. The finding is real. `setEditorScale` accepted every factor above zero,
positive infinity included, and `Vst3EditorSession::applyScale` handed `std::lround(width * m_scale)`
a product past the rounding type's range: `lround` of an infinity or of an out-of-range product
raises a domain error and returns a value that is no size at all, and that value went straight into
`IPlugView::onSize` as the view's new size. Against the in-tree VST3 fixture, an editor that is
400 x 300 opened at 100 x 80 — its own minimum — because the host asked it for 0 x 0.

The finding's line number moved: the multiply is `plugins/Vst3Effect/Vst3EditorSession.cpp:267` at
the base revision (34b5e30a24), not 239.

## Evidence before the fix

- `plugins/Vst3Effect/Vst3EditorSession.cpp:339` (base): `m_editorScale = scale > 0.0 ? scale : 1.0;`
  — infinity passes; NaN only fell back because `NaN > 0.0` is false.
- `plugins/Vst3Effect/Vst3EditorSession.h:75` (base): `void setScale(double scale) { m_scale = scale > 0.0 ? scale : 1.0; }`
  — the session-level sibling of the same setter, same hole.
- `plugins/Vst3Effect/Vst3EditorSession.cpp:267` (base):
  `&& resize(static_cast<int>(std::lround(width * m_scale)), static_cast<int>(std::lround(height * m_scale))))`
  — no finiteness or range check before the round, none before the resize.
- Reproduced: `test-2.log` and `test-6.log` both carry
  `FAIL! : ...testAnUnusableScaleKeepsTheEditorsOwnSize() 'm_plugin.editorScaling() == EditorScaling::Unscaled' returned FALSE. (zoom inf: the view was resized to 100x80)`.
- The CLAP twin of this host already rejects a non-finite zoom
  (`plugins/ClapEffect/ClapHostGui.cpp:151`, cluster new-p10-555); the VST3 host did not.

## The fix

- `plugins/Vst3Effect/Vst3EditorSession.cpp:78` — new `scaledSize()` in the file's anonymous
  namespace: the view's width and height at the factor, in pixels, only when both products are
  finite and land in `[0.5, INT_MAX]`; `std::lround` is now reached only with a value it can round.
- `plugins/Vst3Effect/Vst3EditorSession.cpp:289` — `applyScale` asks `scaledSize()` and resizes only
  when it answers true; otherwise the view is asked for nothing and keeps its own size, which is the
  documented outcome for "a view that can do neither".
- `plugins/Vst3Effect/Vst3EditorSession.cpp:363` and `Vst3EditorSession.h:77` — both setters keep only
  a finite, positive factor and store 1.0 otherwise, the same line as ClapHostGui.cpp:151.
- No behaviour changed for a factor that does make a size: 0.5, 1, 1.5 and 3 multiply and round
  exactly as before (`DeviceOptions::MinEditorScale` = 0.5, `MaxEditorScale` = 3 are the bounds the
  device options already enforce for project load and `plugin.options`).

## Test

`tests/src/plugins/Vst3EditorTest.cpp:313` — `testAnUnusableScaleKeepsTheEditorsOwnSize`, in the
existing file for this area, against the real in-tree VST3 fixture with
`VST3_TEST_EDITOR_NO_CONTENT_SCALE=1` so the host, not the view, computes the size. It drives
infinity, NaN, `1e300` (400 x 1e300 is past int's range) and `1e-300` (400 x 1e-300 rounds to no
pixel): each must leave the editor at 400 x 300 with `EditorScaling::Unscaled`, i.e. the view was
never asked to resize. Then the top of the documented zoom range, 3, must still scale to 1200 x 900
by the window, so the new check cannot reject a caller that legitimately uses a big zoom.

No skip: the fixture is built in this tree, and the run reports `8 passed, 0 failed, 0 skipped`.

## Commands and exit codes

All output under `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-444.r1/logs`.

| Step | Command (directory) | Exit | Log |
|---|---|---:|---|
| Baseline build | `cmake --build build --target Vst3EditorTest -j4` (worktree) | 0 | `build-1.log` |
| Baseline run | `ctest -R Vst3EditorTest --output-on-failure` (`build/tests`) | 0 | `test-1.log` |
| Test build with the new case | `cmake --build build --target Vst3EditorTest -j4` (worktree) | 0 | `build-2.log` |
| RED, original product code | `ctest -R Vst3EditorTest --output-on-failure` (`build/tests`) | 8 | `test-2.log` |
| Product build with the fix | `cmake --build build --target zene vst3effect Vst3EditorTest Vst3HostTest Vst3InstrumentIntegrationTest -j4` (worktree) | 0 | `build-3.log` |
| GREEN, editor and host | `ctest -R "Vst3EditorTest\|Vst3HostTest" --output-on-failure` (`build/tests`) | 0 | `test-3.log` |
| Family run, sibling binaries absent | `ctest -R "Vst3\|PluginNativeEditor\|EffectEditorTeardown\|ClapHost" --output-on-failure` (`build/tests`) | 8 | `test-4.log` — 8 "Not Run": those executables were not built in this tree |
| Build the rest of the family | `cmake --build build --target EffectEditorTeardownTest PluginNativeEditorTest ClapHostTest Vst3BusMapTest Vst3ChunkProbeTest Vst3EffectIntegrationTest Vst3InstrumentFixtureProbe Vst3InstrumentTest -j4` (worktree) | 0 | `build-4.log` |
| GREEN, whole family | `ctest -R "Vst3\|PluginNativeEditor\|EffectEditorTeardown\|ClapHost" --output-on-failure` (`build/tests`) | 0 | `test-5.log` — 11/11 passed |
| 4b save the product patch | `git diff -- plugins/Vst3Effect/Vst3EditorSession.cpp plugins/Vst3Effect/Vst3EditorSession.h > .../logs/fix.patch` (worktree) | 0 | `fix.patch`, 93 lines |
| 4b reverse it | `git apply -R .../logs/fix.patch` (worktree) | 0 | fix removed |
| Rebuild without the fix | `cmake --build build --target zene vst3effect Vst3EditorTest -j4` (worktree) | 0 | `build-5.log` |
| RED, fix removed | `ctest -R Vst3EditorTest --output-on-failure` (`build/tests`) | 8 | `test-6.log` — `zoom inf: the view was resized to 100x80` |
| 4b reapply it | `git apply .../logs/fix.patch` (worktree) | 0 | fix restored |
| Rebuild with the fix | `cmake --build build --target zene vst3effect Vst3EditorTest -j4` (worktree) | 0 | `build-6.log` |
| GREEN again | `ctest -R Vst3EditorTest --output-on-failure` (`build/tests`) | 0 | `test-7.log` |
| Family after the commit | `ctest -R "Vst3\|PluginNativeEditor\|EffectEditorTeardown\|ClapHost" --output-on-failure` (`build/tests`) | 0 | `test-8.log` — 11/11 passed |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-1.log` — `RESULT: PASS`, complexity and file-length "no new item in your files" |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p10-444` | 0 | `submit-1.log` — `RESULT: PASS - submit`, no FAIL |

The direct binary run (`./Vst3EditorTest`, `build/tests`, exit 0) printed
`VST3_EDITOR_SCALE_GUARD_EVIDENCE infinity, NaN, 1e300 and 1e-300 keep 400x300, zoom 3 -> 1200x900`
and `Totals: 8 passed, 0 failed, 0 skipped`.

## Files changed

- `plugins/Vst3Effect/Vst3EditorSession.cpp`
- `plugins/Vst3Effect/Vst3EditorSession.h`
- `tests/src/plugins/Vst3EditorTest.cpp`
- `docs/qwen-fixes-2026-10/cluster-new-p10-444.md` (this report)

Both product files are already registered in `tests/fork-sources.txt`; no registration file changed.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** With the
   product hunks reversed (`git apply -R fix.patch`, exit 0) and rebuilt (`build-5.log`, exit 0),
   `ctest -R Vst3EditorTest` exited 8 with
   `FAIL! ... testAnUnusableScaleKeepsTheEditorsOwnSize() ... (zoom inf: the view was resized to 100x80)`
   (`test-6.log`). Restored (`git apply fix.patch`, exit 0) and rebuilt (`build-6.log`, exit 0), the
   same command exited 0 (`test-7.log`). The first RED run, before the fix ever existed, is
   `test-2.log` (exit 8).
2. **Deterministic.** No sleeps, no wall-clock timing, no threads. The test injects the value
   (`setEditorScale` with infinity, NaN, 1e300, 1e-300) and reads state that the host produced
   synchronously inside `openEditor`: the reported `EditorScaling` and the view's size. The seam is
   the existing `VST3_TEST_EDITOR_NO_CONTENT_SCALE` fixture switch, which makes the host compute the
   size instead of the view; the assertion does not depend on what `lround` returns, only on the
   view not being resized at all.
3. **Cause and complete.** Both setters of the zoom were checked and both now keep only a finite,
   positive factor (`Vst3EditorSession.cpp:363`, `Vst3EditorSession.h:77`), matching the CLAP sibling
   `ClapHostGui.cpp:151` that was fixed under cluster new-p10-555. The only caller of either is
   `HostedPlugin::openEditor` (with `m_editorScale`) and the only caller of `applyScale` is
   `open()`; `Vst3Effect::openNativeEditor` passes `deviceOptions().editorScale`, a float already
   clamped to `[0.5, 3]` by `DeviceOptions.cpp:113` and `ControlCommandsDeviceParams.cpp:170`. The
   wider path — the multiplication into `int` — is guarded at the multiply, and no other
   `lround(width * scale)` exists in this host (`grep lround`: only Vst3EditorSession.cpp:85-86).
   The header changed, so `zene`, `vst3effect`, `Vst3EditorTest`, `Vst3HostTest` and
   `Vst3InstrumentIntegrationTest` were rebuilt (`build-3.log`) and the family re-run (11/11 passed).
4. **No collateral damage.** No save or load path changed: `DeviceOptions` still writes and reads
   `editor-scale` exactly as before, and a float in `[0.5, 3]` takes the same path through
   `setEditorScale` and `applyScale` as it did. The new check accepts any product that lands in
   `[0.5, INT_MAX]`, so the largest documented zoom (3 on a 400-pixel view, 1200) still scales —
   asserted in the same test. A project saved before this change opens its editor at the same size.
5. **Verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE** — the two code references above show
   the pre-fix code, and `test-2.log` / `test-6.log` show it producing an invalid resize.
6. **Realtime.** Nothing here runs on the audio thread: `Vst3EditorSession` is the main-thread
   editor session (`open`/`close`/`applyScale` are called from `HostedPlugin::openEditor`), and the
   change adds only comparisons and `std::isfinite` on doubles. No allocation, lock, wait, signal or
   I/O was added.
7. **Undo.** No command, model setter or undo step is touched; the diff has no `ControlCommands`
   file and no `Song`/record/transport file, so no state sequence applies.
8. **GUI.** Nothing under `src/gui` changed; the editor window itself is driven by the existing
   `Vst3EditorTest` cases and by this one, which opens and closes the fixture's real editor view.

## Other findings

- `Vst3EditorSession::resize` (and `HostedPlugin::resizeEditor`) still pass a non-positive width or
  height to the view, where CLAP's `HostedPlugin::resizeEditor` refuses them (`ClapHostGui.cpp:175`).
  Not part of this finding and not changed here.
- This tree registers sibling test binaries it does not build by default: an unmodified family
  `ctest -R "Vst3|..."` reports 8 "Not Run" until those targets are built (`test-4.log`).
