FIXED

# cluster new-p17-142 — BUG 2: toggling the editor left its saved visibility stale

## The defect (REAL)

`RemotePlugin::toggleUI()` sent `IdToggleUI` and touched nothing else
(`include/RemotePlugin.h:210-215` at the branch base `34b5e30a2`):

```cpp
virtual void toggleUI()
{
    lock();
    sendMessage( IdToggleUI );
    unlock();
}
```

Its two siblings, in the same class, do record what they did:
`RemotePlugin::showUI()` sets `m_uiVisible = 1` (`src/core/RemotePlugin.cpp:848-854`, the write at
`:852`) and `RemotePlugin::hideUI()` sets it to 0 (`src/core/RemotePlugin.cpp:874-880`, the write at
`:878`). The cache is the value a
save writes: `VstPlugin::saveSettings()` (the `m_embedMethod == "none"` branch, i.e. exactly the branch
that toggles through the base class) writes `guivisible` from `cachedUIVisible()`
(`plugins/VstBase/VstPlugin.cpp:266-273`, the read at `:269`) and omits the attribute only while the
value is `-1`. So: query the visibility, toggle the editor, save — and the project gets the state from
*before* the toggle, which is the finding.

The client cannot correct the cache either: it answers no toggle, it flips its own window and returns
(`plugins/VstBase/RemoteVstPlugin.cpp:568-581`; only `IdIsUIVisible` is answered, `:584-592`). And
`VstPlugin::toggleUI()` routes to the base class exactly when the editor is not embedded
(`plugins/VstBase/VstPlugin.cpp:297-305`), which is the same case the save reads the cache for.

Intent, in the header itself: `cachedUIVisible()` is documented as "the last known editor visibility,
without asking the client … Saving a project reads this, so a save never waits for the client"
(`include/RemotePlugin.h:269-271`), and `m_uiVisible` as "from a query, a show or a hide, or a late
reply read by any wait" (`:396-399`). A toggle is one of the ways the state changes, so a toggle that
leaves the cache alone makes the documented value false.

## The fix

`include/RemotePlugin.h:210-221` — `toggleUI()` now flips the value it last knew, inside the same lock
it sends under:

```cpp
lock();
sendMessage( IdToggleUI );
const int visible = m_uiVisible;
if( visible >= 0 ) { m_uiVisible = visible == 1 ? 0 : 1; }
unlock();
```

- Flip, not invalidate: the client's state really did flip, so the flipped value is the truth; writing
  `-1` would drop `guivisible` from every project saved after a toggle (restored visibility lost).
- `-1` (never learned) stays `-1`: there is nothing to flip and a save keeps omitting the attribute
  instead of writing a state the host never saw. That is the one behaviour the fix deliberately does
  not change, and `togglingAnUnknownVisibilityStaysUnknown()` pins it.
- `std::atomic<int>` load and store, as `showUI()`/`hideUI()` already do (`src/core/RemotePlugin.cpp:852`,
  `:878`); `m_uiVisible` is atomic precisely because `processMessage()` writes it from the audio thread
  (`src/core/RemotePlugin.cpp:1246`, comment at `include/RemotePlugin.h:398`). `toggleUI()` is a
  main-thread function: no caller on the audio path (`VestigeInstrumentView::toggleGUI()`
  `plugins/Vestige/Vestige.cpp:829-836`, `VstEffectControlDialog::showUI()` wiring
  `plugins/VstEffect/VstEffectControlDialog.cpp:85`), and it adds no allocation, lock, wait, log or I/O.
- Completeness: `sendMessage( IdToggleUI )` has exactly one host site (this one); the two host siblings
  (`showUI`, `hideUI`) already set the cache; `VstPlugin` is the only override and delegates to this
  function in the branch where the cache is what a save reads; `Lv2ViewBase::toggleUI()` and
  `Carla::toggleUI(bool)` are different classes that do not own this cache. The member comment
  (`include/RemotePlugin.h:396-397`) now names the toggle too.

## Test matrix (written before the change)

| Path | Case | How |
|---|---|---|
| normal | query (client says visible) → toggle → save's value | `togglingTheEditorKeepsTheSavedVisibilityCurrent()`, twice, cache and a fresh query checked each time |
| failure | client answers no query (cache `-1`), then a toggle | `togglingAnUnknownVisibilityStaysUnknown()` with the `deafquery` stand-in |
| sibling | `showUI()`/`hideUI()` keep their absolute write | unchanged code, no test added (they already set 0/1, `src/core/RemotePlugin.cpp:852,878`) |
| exhaustion / reconfiguration | none: the toggle is one small message under the existing lock, no buffer, count or queue is involved | — |
| audio thread | the flip is one atomic store on the main thread; the audio thread's existing late-reply write is untouched | `RemotePluginClientE2ETest` allocation probes still pass (full binary, 35 passed) |
| platform | header-only inline change, no new API; the stand-in client is POSIX-only, so the two cases are compiled under `REMOTE_PLUGIN_E2E_FAKE_CLIENT` (`tests/CMakeLists.txt:4618-4631`) | no skip added |

Prerequisites confirmed before editing: `isUIVisible()` (`include/RemotePlugin.h:251-266`),
`cachedUIVisible()` (`:271`), the deterministic stand-in client (`tests/src/plugins/FakeRemotePluginClient.cpp`,
built as a dependency of the test, `tests/CMakeLists.txt:4626`), the `ScopedQueryReplyBudget` seam
(`tests/src/core/RemotePluginClientE2ETest.cpp:271-284`).

## The tests

- `tests/src/core/RemotePluginClientE2ETest.cpp:1290-1321`, declaration at `:1299` — `togglingTheEditorKeepsTheSavedVisibilityCurrent()`:
  query → `cachedUIVisible() == 1`; `toggleUI()`; `cachedUIVisible() == 0` **without a second query**
  (the save's path); a fresh query returns 0 (the client flipped too); toggle back, same in reverse.
  This is the regression: it fails without the fix.
- `tests/src/core/RemotePluginClientE2ETest.cpp:1323-1345`, declaration at `:1329` — `togglingAnUnknownVisibilityStaysUnknown()`:
  the `deafquery` client leaves the cache at `-1`; a toggle keeps it at `-1`. This is the guard for the
  boundary the fix must not move; it passes before and after, by design.
- `tests/src/plugins/FakeRemotePluginClient.cpp:190-206` — the stand-in client now remembers its editor
  visibility and flips it on `IdToggleUI` (wire id 17), like the real client flips its window; every mode
  still starts visible, so every existing answer is unchanged (`latequery`'s fixed "1"-then-"0" is kept
  explicitly). The toggle is handled at `:451-453`.
- `tests/upstream-modifications.txt` — the three modified files registered with their reasons.

No skip, no `QEXPECT_FAIL`, no timing: both tests use the deterministic stand-in client and the
`ScopedQueryReplyBudget` seam (5 s) so a loaded machine cannot turn a reply into a timeout; no
`sleep_for` in either test.

## Evidence (exit codes as observed; logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-142.r1/logs`)

| Step | Command | Exit | Log |
|---|---|---|---|
| RED build, product unchanged | `cmake --build build --target RemotePluginClientE2ETest FakeRemotePluginClient -j4` (worktree) | 0 (log ends at `[100%] Built target RemotePluginClientE2ETest`, 0 lines matching `error`) | `build-1.log` |
| **RED** | `cd build/tests && ./RemotePluginClientE2ETest togglingTheEditorKeepsTheSavedVisibilityCurrent` | **1** — `Actual (plugin.cachedUIVisible()): 1`, `Expected (0): 0` at `RemotePluginClientE2ETest.cpp:1315` | `red-1.log` |
| RED, guard case | `./RemotePluginClientE2ETest togglingAnUnknownVisibilityStaysUnknown` | 0 (unchanged behaviour, as designed) | `red-2-guard.log` |
| GREEN build | `cmake --build build --target zene RemotePluginClientE2ETest -j4` | 0 | `build-2.log` |
| **GREEN** | `./RemotePluginClientE2ETest togglingTheEditorKeepsTheSavedVisibilityCurrent` | **0** | `green-1.log` |
| GREEN, whole binary | `./RemotePluginClientE2ETest` | 0 — `35 passed, 0 failed, 0 skipped` | `e2e-full-1.log` |
| Header includers rebuilt | `cmake --build build --target zene vstbase vestige vsteffect zynaddsubfx RemotePluginAudioPortsTest PluginPortsMigrationTest VestigeMidiHandoffTest RemotePluginClientE2ETest -j4` | 0 | `build-4-headers.log`, `build-5-headers-exit.log` |
| Family ctest | `cd build/tests && ctest -R '^(RemotePluginAudioPortsTest\|RemotePluginClientE2ETest)$' --output-on-failure` | **0** — 2/2 (`31.41 s`, `10.94 s`) | `test-1-family-green.log` |
| More includers built | `cmake --build build --target ZynAddSubFxInstrumentTest RemotePluginShmFifoTest RemotePluginAudioPortsShmCompileCheck VstEffectControlsTest -j4` | 0 | `build-8-more-includers.log` |
| Those tests | `ctest -R '^(RemotePluginShmFifoTest\|ZynAddSubFxInstrumentTest\|VstEffectControlsTest)$' --output-on-failure` | 0 — 3/3 | `test-3-built-includers.log` |
| Gates | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** — 8/8 PASS | `feature-check-1.log` |

### 4b — proof that the test catches the bug

| Step | Command | Exit | Log |
|---|---|---|---|
| save the product diff | `git diff -- include/RemotePlugin.h > <logs>/fix.patch` | 0 | `step4b-commands.log` |
| reverse it | `git apply -R <logs>/fix.patch` | 0 (`git diff --stat` then showed only the two test files) | `step4b-commands.log` |
| rebuild reversed | `cmake --build build --target zene RemotePluginClientE2ETest -j4` | 0 | `build-6-reversed.log` |
| **RED again** | `./RemotePluginClientE2ETest togglingTheEditorKeepsTheSavedVisibilityCurrent` (from `build/tests`) | **1** — same `1 != 0` at `:1315` | `red-3-reversed.log` |
| re-apply | `git apply <logs>/fix.patch` | 0 (`include/RemotePlugin.h | 9 ++++++++-`) | `step4b-commands.log` |
| patch identical to the diff | `diff -q current-header.diff fix.patch` | 0 | `step4b-commands.log` |
| rebuild restored | `cmake --build build --target zene RemotePluginClientE2ETest -j4` | 0 | `build-7-restored.log` |
| **GREEN again** | `./RemotePluginClientE2ETest togglingTheEditorKeepsTheSavedVisibilityCurrent togglingAnUnknownVisibilityStaysUnknown` | **0** — `4 passed, 0 failed` | `green-2-both.log` |

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.**
   Reverted (`git apply -R fix.patch`, rebuilt in `build-6-reversed.log`): `red-3-reversed.log` EXIT=1,
   `Actual (plugin.cachedUIVisible()): 1 / Expected (0): 0` at `RemotePluginClientE2ETest.cpp:1315`.
   Restored (`git apply fix.patch`, rebuilt in `build-7-restored.log`): `green-2-both.log` EXIT=0,
   `4 passed, 0 failed`. The first RED, before any product change existed, is `red-1.log` EXIT=1.
2. **The test is deterministic.** No sleep and no wall-clock assertion: the two cases run against the
   deterministic stand-in client (`FakeRemotePluginClient`, spawned by the existing `startClient()`
   helper) and widen the query reply window with the product's own seam
   `RemotePlugin::setQueryReplyTimeoutForTesting()` through `ScopedQueryReplyBudget` (`5 s`); the
   unknown-state case uses the client's `deafquery` mode, which is a mode, not a timing. Nothing is
   injected into the product's state: the cache is set by the real query and the real toggle.
3. **At the cause and complete.** The only host sender of `IdToggleUI` is `RemotePlugin::toggleUI()`
   (the header body changed); both host siblings (`showUI` `src/core/RemotePlugin.cpp:848-854`,
   `hideUI` `:874-880`) already write the cache; the only override, `VstPlugin::toggleUI()`
   (`plugins/VstBase/VstPlugin.cpp:297-305`), delegates here; the only reader, `VstPlugin::saveSettings()`
   (`:266-273`), is the path the finding names; `Lv2ViewBase::toggleUI()` and `Carla::toggleUI(bool)` are
   different classes with no access to this cache. The register/reset of the member
   (`src/core/RemotePlugin.cpp:271`, the per-connection reset) and the late-reply write (`:1246`) are unchanged.
4. **No collateral damage.** The patch touches one product function body and two comments; no project
   format, loader, limit or check changed, so old projects load and render as before (`VstPlugin::saveSettings`
   still omits `guivisible` when the value is `-1`, now only for a genuinely unknown state). The one
   behavioural boundary — an unknown visibility — is pinned green before and after
   (`red-2-guard.log`, `green-2-both.log`). The full `RemotePluginClientE2ETest` binary (35 tests,
   including the allocation probes and every stand-in mode) passes, and `RemotePluginAudioPortsTest`,
   `RemotePluginShmFifoTest`, `ZynAddSubFxInstrumentTest`, `VstEffectControlsTest`,
   `VestigeMidiHandoffTest` and `PluginPortsMigrationTest` were rebuilt and run after the header change.
   There is no new control command, no new undo step, and nothing new on the audio thread (item 3).
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not claimed: the verdict is `FIXED`, and the pre-fix
   code is quoted above (`include/RemotePlugin.h:210-215` at the branch base `34b5e30a2`, verified with
   `git show HEAD~1:include/RemotePlugin.h`), and the RED runs exercise exactly that code.

## Other findings (not fixed here)

- `PluginPortsMigrationTest` fails 4 of 105 cases in this worktree for reasons outside this change: the
  STK rawwaves are missing (`thirdparty/stk-rawwaves/marmstk1.raw`, `sinewave.raw` — reported under the
  parent project path) so `malletsVoiceLimitIsEnforcedPerInstrument` and `slice8PluginsAreLiveAndExact`
  see silence, and the SWH LADSPA fixtures (`amp`, "SWH Decimator") are not installed for
  `ladspaEffectSurvivesFailedInstantiationsDuringSampleRateChange` and `nonRealtimeLadspaEffectsAreInvalid`.
  Recorded in `test-2-wider-family.log` (EXIT=8). None of the four touches `RemotePlugin`.
- `RemotePluginShmFifoTest` and `ZynAddSubFxInstrumentTest` were configured but never built in this
  build tree, so a wider `ctest -R` reported them "Not Run"; built and run here, both pass
  (`build-8-more-includers.log`, `test-3-built-includers.log`). A full `cmake --build build` is refused by
  the environment's build guard (`build-3-all.log`: "build a named target"), so the includer set was
  built by name instead.
