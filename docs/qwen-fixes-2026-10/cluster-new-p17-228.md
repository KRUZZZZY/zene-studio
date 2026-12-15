FIXED

# Cluster new-p17-228 — new automation clips stay uncompensated until the next latency poll

Finding (Luna patrol, historical `src/core/AutomationLatency.cpp:177`): "Clips start with zero latency,
and adding or cloning a clip does not trigger a refresh. The poll runs every 250 ms." Branch
`bugs/qwen-new-p17-228` at `8e48d6bd35` + this commit. Unit: `new-p17-228`.

## Verdict: REAL

| Evidence (pre-fix tree) | What it shows |
| --- | --- |
| `include/AutomationClip.h:498` | `int m_latencyFrames[2]{ 0, 0 };` — a clip's two latency banks start at 0, i.e. "no compensation" |
| `src/core/AutomationClip.cpp:141-175` (copy ctor) | copies `m_objects`, `m_liveTarget`, the curve — but **not** the source's latency; a clone therefore starts at 0 |
| `src/core/AutomationLatency.cpp:259` | `refresh()` — the only writer of those banks; it walks every clip through `forEachAutomationClip` (`:121`) and publishes (`refreshClips`, `:287`) |
| `src/core/AutomationLatency.cpp:246-256` | `poll()` starts a `QTimer` whose timeout calls `refresh()` — the 250 ms cadence (`:54`) the finding names |
| `src/core/AutomationLatency.cpp:273-277` (`refreshAfterProjectLoad`) and `:239` (`setEnabled`) | the only other two callers of the walk: project load and the on/off switch |
| `src/core/AutomationLatency.cpp:196` + `:369` | the read paths (`ReadSnapshot::latencyFrames`, `readTime`) use exactly these bank values, so a clip whose banks are still 0 is read uncompensated |
| no caller of `refresh()` in `src/core/AutomationClip.cpp` at HEAD | nothing on the create/clone/target-add path published a latency |

Consequence: a clip created (and then given its target) or cloned while compensation was on was read at
the drawn tick — the curve applied where the undelayed signal would be — until the next poll tick, and for
the whole render when an export starts before it. Tests never see a poll (no event loop), which is why the
existing cases always called `setEnabled(true)`/`refresh()` after building the clip.

## The fix (smallest change at the cause)

- `include/AutomationLatency.h:96` + `src/core/AutomationLatency.cpp:261-271` —
  `AutomationLatency::refreshAfterClipEdit()`: the control-thread hook a clip edit uses to publish the new
  upstream latency now. It refuses while compensation is off (every bank entry is 0 already, so an old
  project's bytes and render are untouched) and on the audio thread
  (`RealtimeScope::isActive() || engine->isRenderThread()`: the walk allocates and takes clip mutexes, so
  the poll takes the edit up there, exactly as before). Otherwise it runs the poll's own path, `refresh()`
  → `refreshAs(enabled(), false)` → `refreshClips(...)`, i.e. one fill of the free bank and one atomic
  publication — the same code the 250 ms timer already runs four times a second, so no new cost class.
- `src/core/AutomationClip.cpp:171-174` (copy constructor) — right after the existing
  `noteAutomationGrowth` tell, and with no clip mutex held (the copy is already in its track: `Clip`'s copy
  constructor added it there). This is the clone half of the finding.
- `src/core/AutomationClip.cpp:203-212` (`addObject`, in the existing exit-struct `TellSong` that runs
  after the `QMutexLocker` is released) — the "targets added" half of the finding's suggested fix. Every
  path that gives a clip a target goes through here: the arranger drop
  (`src/gui/clips/AutomationClipView.cpp:455`), the automation editor
  (`src/gui/editors/AutomationEditor.cpp:2271`), dropping a control on an automation track
  (`src/gui/tracks/AutomationTrackView.cpp:84` — it creates the clip and then calls `addObject`) and the
  load/undo target restore (`AutomationClip::resolveAllIDs` → `addObject`).

Siblings and callers checked and deliberately left alone:

- `removeObject` (`AutomationClip.cpp:236`) is the same kind of edit, but its callers include
  `AutomationClip::objectDestroyed` (a target model's destructor) and `W3EngineTest`'s
  `removeTargetAfterObjectsUnlock`, which calls `removeObject` **from inside** a
  `refreshClips` walk through the `objectsSnapshot()` probe. Publishing from there would re-enter the
  publication from the middle of a walk. The existing test
  `W3EngineTest::mixedLatencyTargetsAreRejectedUntilCompatible` already pins the contract for that path
  (it refreshes explicitly after the removal), so it stays on the poll. Reported under Other findings.
- `Track::addClip` is not the right hook: `Clip`'s constructors call it before the derived
  `AutomationClip` members exist, so at that moment a new clip (and a copy) has no targets and a walk
  would correctly publish 0.
- `InlineAutomation::automationClip()` builds an `AutomationClip(nullptr)` that is never in a track, so it
  is outside `forEachAutomationClip` both before and after this change; its latency was never refreshed
  and still is not (unchanged behaviour).
- No control command was added or changed (the ControlCommandsSnapshot canary is untouched), no saved
  attribute changed (a project saved before and after this fix is byte-identical), and no undo step is
  created (a refresh is not journalled; undo of an automation edit stays one step).

Realtime: the audio thread's work is unchanged — it still only reads a pinned bank
(`latencyFramesForSnapshot`). The new hook runs on the control thread, is a no-op on the render thread or
inside a `RealtimeScope`, and allocates nothing on the audio path. Local TSan does not run on this box;
the reasoning above is the basis for the concurrency claim: the publication is the existing
double-buffer + generation-word protocol, called from a control-thread edit.

## Regression test

New target `tests/src/core/AutomationLatencyRefreshTest.cpp` — a separate file because
`tests/src/core/W3EngineTest.cpp` (the area's test file) sits at **exactly 500 code lines**, the
file-length ratchet's limit: measured with the gate's own `code_lines()` function, any line added there
fails `tests/file-length-gate.sh`. Registered in `tests/CMakeLists.txt` (target),
`tests/fork-sources.txt` (fork-NEW file), `tests/all-sources.txt` (re-derived: the manifest's own verify
step prints REPRODUCES) and the divergence ledger `tests/upstream-modifications.txt`.

Three cases, no sleeps, no event loop, no wall-clock timing:

1. `aNewClipsTargetArrivalPublishesItsLatency` — compensation on with no automation clip in the song, then
   `Track::create(Automation)` + `createClip` + `addObject(model)`: the clip must already read 4000 frames
   (`clip->latencyFrames()`) and the per-tick read at tick 96 must be the curve at tick 96-lag. Pre-fix:
   frames 0.
2. `aClonedClipStartsWithItsSourcesLatency` — a compensated clip is cloned; `clone()->latencyFrames()`
   must be 4000 without any refresh call. Pre-fix: 0.
3. `compensationOffPublishesNoLatency` — with compensation off the same edits publish nothing (frames 0,
   the read stays where the curve is drawn), so an old project renders as before; this case passes before
   and after the fix and is the off-path guard, not the red case.

## Commands and exit codes (this session, all logs in

`/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-228.r1/logs`)

| # | Command (cwd) | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `git add tests/src/core/AutomationLatencyRefreshTest.cpp; bash tests/all-sources-reproduce.sh` | 1 (before the manifest line, prints the missing path) | `all-sources-1.log` |
| 2 | `sed -i '2904a tests/src/core/AutomationLatencyRefreshTest.cpp' tests/all-sources.txt; bash tests/all-sources-reproduce.sh` | 0 — `REPRODUCES` | `all-sources-2.log` |
| 3 | `cmake --build build --target AutomationLatencyRefreshTest -j4` (RED tree, no product change) | 0 | `build-3.log` |
| 4 | `cd build/tests && ctest -R AutomationLatencyRefreshTest --output-on-failure` | **8** — `FAIL! aNewClipsTargetArrivalPublishesItsLatency() Actual (frames): 0 / Expected: 4000`; `FAIL! aClonedClipStartsWithItsSourcesLatency() Actual (cloneFrames): 0` | `test-1-red.log` |
| 5 | `cmake --build build --target zene AutomationLatencyRefreshTest W3EngineTest AutomationPreFirstValueTest InstrumentLatencyPdcTest AutomationClipDisconnectTest -j4` (with the fix) | 0 | `build-4.log` |
| 6 | `cd build/tests && ctest -R AutomationLatencyRefreshTest --output-on-failure` | **0** — `100% tests passed out of 1` | `test-2-green.log` |
| 7 | `cd build/tests && ctest -R 'AutomationLatencyRefreshTest\|W3EngineTest\|AutomationPreFirstValueTest\|InstrumentLatencyPdcTest\|AutomationClipDisconnectTest' --output-on-failure` | **0** — 5/5 passed (`AutomationPreFirstValueTest` 1.60 s, `InstrumentLatencyPdcTest` 3.41 s, `W3EngineTest` 2.34 s, `AutomationLatencyRefreshTest` 0.81 s, `AutomationClipDisconnectTest` 3.77 s) | `test-3-family.log` |
| 8 | `git diff -- include/AutomationLatency.h src/core/AutomationLatency.cpp src/core/AutomationClip.cpp > LOGS/fix.patch` | 0 (86-line patch) | `fix.patch` |
| 9 | `git apply -R LOGS/fix.patch` | 0 | — |
| 10 | `cmake --build build --target AutomationLatencyRefreshTest -j4` (product change reverted) | 0 | `build-5-reverted.log` |
| 11 | `cd build/tests && ctest -R AutomationLatencyRefreshTest --output-on-failure` | **8** — the same two assertions fail (`frames` 0, `cloneFrames` 0) | `test-4-red-after-revert.log` |
| 12 | `git apply LOGS/fix.patch` | 0 | — |
| 13 | `cmake --build build --target AutomationLatencyRefreshTest -j4` (fix back) | 0 | `build-6-reapplied.log` |
| 14 | `cd build/tests && ctest -R AutomationLatencyRefreshTest --output-on-failure` | **0** — `100% tests passed out of 1` | `test-5-green-reapplied.log` |
| 15 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** — `RESULT: PASS`, 8/8 rows PASS (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity` "no new item in your files", `file-length` "no new item in your files") | `gates-1.log` |

Steps 8-14 are the 4b proof: the same binary, rebuilt against the reverted product files, fails on exactly
the two new assertions, and passes again once the fix is re-applied.

## Test matrix

| Path | Covered by | Result |
| --- | --- | --- |
| Normal: compensation on, clip created then given its target | case 1 (frames + the shifted per-tick read) | fails pre-fix, passes with the fix |
| Normal: clone of a compensated clip | case 2 | fails pre-fix, passes with the fix |
| Reconfiguration: compensation off, same edits | case 3 (frames 0, read at the drawn tick) | passes before and after (no behaviour change while off) |
| Exhaustion / busy bank: publication skipped when the free bank is held | `refreshClips(on, false)` returns false and the poll republishes; unchanged code path, no wait added on any thread | not separately driven (pre-existing, covered by `W3EngineTest::latencyRefreshKeepsOneReadOnPublishedClipValues`) |
| Audio thread: no allocation, lock, wait or log added | the hook returns before any work on the render thread / under `RealtimeScope`; the audio read path is untouched (`ReadSnapshot`) | reasoned, no allocation site added on the render path |
| Undo: one honest step | no journal write added; `control.undo` paths untouched | `W3EngineTest` family green (incl. the `automation.latency_compensation` undo case) |
| Supported platforms, Qt 5 and MSVC | no Qt-6-only API, no new file in the build's target lists beyond one `LMMS_TESTS` entry; `QTimer`, `std::atomic`, `RealtimeScope` are already used by this file | built here with Qt 6 / GCC; cross-platform build not run here |

## Self-check

First `submit_check.py` run (log `submit-check-1.log`): `RESULT: PASS - submit`, no FAIL row, five ASK items.
The final run on this commit is `submit-check-3.log`, also `RESULT: PASS - submit` with the same six PASS rows
and no FAIL.

1. **The regression fails with the product change reverted and passes with it (exit codes).**
   Reverted (`git apply -R logs/fix.patch`, EXIT 0) → rebuild (`build-5-reverted.log`, EXIT 0) →
   `ctest -R AutomationLatencyRefreshTest` **EXIT 8**, `FAIL! aNewClipsTargetArrivalPublishesItsLatency()
   Actual (frames): 0 / Expected: 4000`, `FAIL! aClonedClipStartsWithItsSourcesLatency() Actual
   (cloneFrames): 0 / Expected: 4000` (`test-4-red-after-revert.log`). Re-applied (`git apply logs/fix.patch`,
   EXIT 0) → rebuild (`build-6-reapplied.log`, EXIT 0) → same command **EXIT 0**, `100% tests passed out of
   1` (`test-5-green-reapplied.log`). The first RED run (before any product change existed) is
   `test-1-red.log`, also EXIT 8 with the same two assertions.
2. **The test is deterministic: no wall-clock timing, sleeps or races.** It never sleeps, waits or polls:
   every timestamp comes from injected values — a test-local `partd::LatentDelayEffect` that reports
   exactly 4000 frames (`tests/src/core/AutomationLatencyRefreshTest.cpp:53` and `:83`), the channel's PDC
   set explicitly to 0 (`setInputLatencyFrames(0)`, `:87`), ramp nodes at fixed ticks (0 and 192,
   `:68-73`) and a fixed probe tick (96, `:57`). The expected compensated read is computed from
   `AutomationLatency::ticksFor(LatencyFrames, Engine::framesPerTick())`, not assumed, and the case asserts
   `lag >= 1` and a drawn/compensated separation first, so a fixture that could not distinguish the two
   fails loudly. Nothing waits for the 250 ms poll: QTest runs no event loop, so the `QTimer` created by
   `setEnabled(true)` cannot deliver a timeout, and the assertions run in the same call as the edit. No
   thread is started by the test, so it has no race window.
3. **The fix is at the cause and complete.** The cause is that the banks (`include/AutomationClip.h:498`)
   are only written by the walk that `refresh()` runs, and no clip edit called it. Both edits the finding
   names now do (`src/core/AutomationClip.cpp:174` copy constructor, `:210` `addObject`), through one new
   control-thread entry point (`src/core/AutomationLatency.cpp:261`) that reuses the poll's own publication
   path. Every caller of `addObject` (the three GUI drop paths and `resolveAllIDs`' load/undo restore) and
   the other two `refresh()` callers (`setEnabled`, `refreshAfterProjectLoad`) were checked; the siblings
   `removeObject`, `Track::addClip` and `InlineAutomation::automationClip()` are analysed above with the
   reason each stays as it is, so nothing is left half-published between the two paths. Every target that
   includes the changed header was rebuilt: `zene`, `AutomationLatencyRefreshTest`, `W3EngineTest`,
   `AutomationPreFirstValueTest`, `InstrumentLatencyPdcTest`, `AutomationClipDisconnectTest`
   (`build-4.log`, EXIT 0), and the five-test family passes (`test-3-family.log`, EXIT 0).
4. **No collateral damage.** No save/load code and no saved attribute changed, so a project saved before
   this commit reloads byte for byte (the section still writes only `<automation-latency enabled="1"/>`
   and only while on). The new hook is a no-op while compensation is off — case 3
   (`compensationOffPublishesNoLatency`) proves a clip created and cloned with it off keeps frames 0 and is
   read at the drawn tick — and during a project load `refreshAs` returns early on `song->isLoadingProject()`
   (`src/core/AutomationLatency.cpp:279-285`), so a load still publishes once through
   `refreshAfterProjectLoad`. No limit, rejection or check was added anywhere, so no other caller can hit a
   new bound. The other four area tests (including the project-load and undo cases in `W3EngineTest` and
   `AutomationPreFirstValueTest`) pass unchanged.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED. The pre-fix state is
   shown in the Verdict table (`include/AutomationClip.h:498`, `src/core/AutomationClip.cpp:141-175`,
   `src/core/AutomationLatency.cpp:54`, `:196`, `:246-259`, `:273-277`), and the RED runs above show the
   behaviour it produced (frames 0 on a fresh clip and on a clone).

Artifacts by rule: no file under `src/gui` changed (so no screenshot), and no changed file matches
`src/core/Song*`, `src/core/*Record*`, `src/core/*Undo*`, `src/core/*Transport*`, `src/core/*Take*` or
`src/core/AudioEngine*` (so no `state-sequence`).

## Other findings (not fixed here)

1. `AutomationClip::removeObject` (`src/core/AutomationClip.cpp:236`) leaves the published latency stale
   the same way an added target used to: removing the odd target of a mixed-latency clip leaves the clip
   rejected until the next poll, and the existing test compensates with an explicit `latency.refresh()`. A
   follow-up should publish there too — but not from inside `objectsSnapshot()` (the `W3EngineTest`
   probe calls `removeObject` during a walk), so it needs its own deferral decision.
2. `InlineAutomation::automationClip()` (`include/InlineAutomation.h:80-92`) builds an `AutomationClip`
   that is never in a track and therefore never visited by `forEachAutomationClip`; its latency is never
   published, before or after this change.
