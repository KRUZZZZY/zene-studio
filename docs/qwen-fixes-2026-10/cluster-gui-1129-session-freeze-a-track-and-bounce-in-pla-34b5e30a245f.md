FIXED

# Cluster gui-1129 — Track-menu Bounce in place creates no bounced clip or track

## Verdict and what was real

The defect is real on this branch, and it is in the GUI entry point the finding names.

`addTrackRenderActions` puts a **Bounce in place** item on an instrument or sample track's
menu (`src/gui/TrackRenderMenu.cpp:172`). Cluster 917 had already made that item start a
cancellable queue job instead of the blocking verb, but it queued the **output-only** job:
`render.queue_add` with `operation: "bounce"`. That job's completion applies no project edit
at all — `applyBounce` returns an empty result for it:

- `src/core/ControlCommandsRenderBounce.cpp:325` — `if (context->operation == QLatin1String("bounce")) { return {}; }`
  (the job finishes `done`, with a WAV on disk and nothing in the song;
  `src/core/RenderQueueBounce.cpp:239` then reports the job as done with an empty apply result);
- `src/core/ControlCommandsRenderQueue.cpp:173` — `render.queue_add` routes `operation: "bounce"`
  to `queueTrackBounceOutput`, the "written as a WAV artefact" path.

The track-insertion path the menu was missing is `bounce_land`: `applyBounce` dispatches it at
`src/core/ControlCommandsRenderBounce.cpp:337` to `applyBounceLand` (`:200`), which lands the
render on a new sample track at the range's start, mutes the source and records **one** undo
step. The product's own words for that verb are the menu label: `bounce.land` is described as
"Bounce a track in place, the way a DAW's 'bounce to audio' does" and
"bounce.in_place stays the render-only verb" (`src/core/ControlCommandsBounceLand.cpp:119-125`).
So a menu item called Bounce in place that never puts audio in the project is the wrong wiring,
not the intended contract — and the GUI sweep saw exactly that ("no new bounced audio clip or
track appeared").

The fix is at that cause and nowhere else: `src/gui/TrackRenderMenu.cpp:75-88` now sends
`render.queue_bounce` with `freeze_track` for Freeze track and `bounce_land` for Bounce in
place. The output-only helper and its include went with it (no dead code). No command, schema,
undo class, save format, engine or audio-path code changed, so the command snapshot canary does
not move.

Siblings and callers checked (unchanged, and consistent with the fix):

| Path | Verb | Effect after this fix |
|---|---|---|
| `src/gui/TrackRenderMenu.cpp:172` (this menu) | `render.queue_bounce` `bounce_land` | lands audio in the project (the fix) |
| `src/gui/shell/ShellCommandMenus.cpp:285` "Bounce to New Track" | `render.queue_bounce` `bounce_land` | unchanged; the shell menu already had the landing entry |
| `src/gui/shell/ShellCommandMenus.cpp:287` "Bounce in Place" | `render.queue_add` `bounce` | unchanged; a render-only entry in a menu that also offers the landing one |
| `bounce.in_place`, `bounce.land`, `freeze.track` (synchronous verbs) | unchanged | unchanged compatibility contracts |
| `flatten`, `range_bounce`, `freeze_region` queue operations | unchanged | unchanged |

The one thing this menu could not do before is the thing the finding reports: land a bounce.

## Regression test

`tests/src/gui/RenderMenuQueueTest.cpp` (the existing file for this menu's render entries;
already registered in `tests/fork-sources.txt`) — three new cases, plus two small helpers
(`queuedJob`, `waitForJob`) and a stronger `cancelAndDrain`:

- `trackMenuBounceInPlaceQueuesTheLanding` (`:240`) — builds the real menu, triggers the real
  `QAction`, and asserts the queue recorded `bounce_land` (and no `bounce`), **before any event
  processing**, so it says what the menu did, not how fast a render was;
- `trackMenuBounceInPlaceLandsTheAudio` (`:257`) — the landed result: the job completes `done`,
  the rendered file exists at the job's `out`, the song gained a second (Sample) track named
  after the source with one clip, the source is muted, and **one** `control.undo` removes the
  track and unmutes the source;
- `trackMenuBounceInPlaceLandsAudioFromAFrozenTrack` (`:283`) — the sweep's own repro: Freeze
  track from this menu first, then Bounce in place from the frozen track's menu (Unfreeze track
  and Bounce in place), and the bounce still lands.

Determinism: the seam is the test binary pretending to be `zene render` (the same `argv[1] ==
"render"` fake child `tests/src/core/ControlRenderJobTest.cpp` uses), and the wait is the
child's exit delivered through `render.queue_report` — no sleep is the oracle, no assertion is
about elapsed time. The completion poll's 15 s bound is a hang bound only.

Test matrix (what each path proves):

| Path | Case | Result |
|---|---|---|
| normal (unfrozen track) | `trackMenuBounceInPlaceQueuesTheLanding`, `…LandsTheAudio` | queued job is `bounce_land`; audio lands; one undo restores |
| the finding's repro (frozen source) | `…LandsAudioFromAFrozenTrack` | lands, source stays frozen and muted |
| failure/refusal | the menu's refusal path (`isUnattendedRun` → `qWarning`, else a dialog) is unchanged; `TrackRenderMenuTest::theMenusOfferTheRightItems` still triggers Bounce in place on an empty track and passes, with no dialog and no crash in the unattended run | family run below |
| exhaustion (queue at capacity) | unchanged code path: `render.queue_bounce` refuses with the queue-full error and the menu shows/logs it; `ControlRenderJobTest` covers the refusal at the command | family run below |
| reconfiguration | not applicable: this entry always renders the whole track (`Range{}`/whole-track), as before |
| audio thread | not applicable: the change is GUI-dispatch code on the main thread; the render and the apply stay where they were (`RenderQueue` main-thread completion) |
| platforms | no new API: `QMenu`/`QAction`, `QJsonObject`, `QTemporaryDir` and sndfile, as the file already used |

## Commands and exit codes

All logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-freeze-a-track-and-bounce-in-pla-34b5e30a245f.r1/logs`
(`$LOG` below). Every exit code below is unpiped.

| Step | Command | EXIT | Log |
|---|---|---|---|
| baseline build of the existing test | `cmake --build build --target RenderMenuQueueTest -j4` | 0 | `build-1.log` |
| RED build (new test, product code unchanged) | `cmake --build build --target RenderMenuQueueTest -j4` | 0 | `build-2-red.log` |
| RED run | `cd build/tests && ctest -R '^RenderMenuQueueTest$' --output-on-failure` | **8** | `test-1-red.log` |
| RED evidence | `Totals: 5 passed, 3 failed, 0 skipped`; `FAIL! trackMenuBounceInPlaceQueuesTheLanding: jobCountFor("bounce_land") Actual 0, Expected 1`; `FAIL! trackMenuBounceInPlaceLandsTheAudio: '!job.isEmpty()' returned FALSE`; `FAIL! trackMenuBounceInPlaceLandsAudioFromAFrozenTrack: '!job.isEmpty()' returned FALSE` | | `test-1-red.log` |
| GREEN build (fix + `zene`) | `cmake --build build --target RenderMenuQueueTest zene -j4` | 0 | `build-3-green.log` |
| interim run (test helper, not product) | `ctest -R '^RenderMenuQueueTest$'` | 8 | `test-2-green.log` — a *cancelled* record of the previous case's job outlived `render.queue_clear` (`RenderQueue::clearFinished` keeps a cancelled job whose id is still current, `src/core/RenderQueue.cpp:540-548`), so the case's lookup found it. Fixed in the test: `cancelAndDrain` now also waits for the queue's own `running` flag, and `queuedJob` takes the newest match |
| GREEN rebuild | `cmake --build build --target RenderMenuQueueTest -j4` | 0 | `build-4-green.log` |
| GREEN run | `ctest -R '^RenderMenuQueueTest$' --output-on-failure` | **0** | `test-3-green.log` |
| family build | `cmake --build build --target TrackRenderMenuTest ControlRenderJobTest ControlBounceRenderTest RenderRangeMenuTest BatchFreezeTest HelpAccessTest -j4` | 0 | `build-5-family.log` |
| family run | `ctest -R '^(RenderMenuQueueTest\|TrackRenderMenuTest\|ControlRenderJobTest\|ControlBounceRenderTest\|RenderRangeMenuTest\|BatchFreezeTest\|HelpAccessTest)$' --output-on-failure` | **0** (7/7 Passed) | `test-4-family.log` |
| 4b save fix | `git diff -- src/gui/TrackRenderMenu.cpp > $LOG/fix.patch` | 0 | `fix.patch` (61 lines) |
| 4b revert | `git apply -R $LOG/fix.patch` | 0 | — |
| 4b RED build | `cmake --build build --target RenderMenuQueueTest -j4` | 0 | `build-6-red-4b.log` |
| 4b RED run | `ctest -R '^RenderMenuQueueTest$' --output-on-failure` | **8** (the same three cases: `bounce_land` 0 vs 1, `!job.isEmpty()` FALSE twice) | `test-5-red-4b.log` |
| 4b restore | `git apply $LOG/fix.patch` | 0 | — |
| 4b GREEN build | `cmake --build build --target RenderMenuQueueTest zene -j4` | 0 | `build-7-green-4b.log` |
| 4b GREEN run | `ctest -R '^RenderMenuQueueTest$' --output-on-failure` | **0** | `test-6-green-4b.log` |
| GUI harness (real `build/zene`, control socket) | `cd build/tests && QT_QPA_PLATFORM=offscreen python3 $LOG/gui-drive-1129.py build/zene $LOG/shots` | **0** (13 checks, 0 failed) | `gui-harness-2.log` |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** (8/8 PASS, `RESULT: PASS`) | `gates-1.log` |

GUI harness: the socket cannot press a `QMenu` item, so the *menu click* is driven by
`RenderMenuQueueTest` (it triggers the real `QAction`), and the harness drives the same job in
the real binary and photographs the resulting state — the frozen track, then the landed
`Bounce lane (bounce)` sample track with its clip, then the state after one undo:

| Screenshot (`window.screenshot`, 1600x1000 PNG) | sha256 |
|---|---|
| `$LOG/shots/1129-1-frozen-track.png` | `2d0a6f3c848ac73490a021ff26418f334d4aa0282b0e1fbc54261b8f142bf1f7` |
| `$LOG/shots/1129-2-bounced-track.png` | `c86d33b2fd74ee24caea07b397903229b03be8c39b0429ef37fad581bf3f392f` |
| `$LOG/shots/1129-3-after-undo.png` | `4cb116cb12f46fef953d6afe8dfef55e513fc4214fc66d34180fb071eb4b5270` |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  RED before the fix: `ctest` EXIT **8**, `test-1-red.log` (`Totals: 5 passed, 3 failed`,
  `jobCountFor("bounce_land") Actual 0 / Expected 1`). Then the fix, and the same command EXIT
  **0** (`test-3-green.log`). Proven again by the procedure's 4b step:
  `git diff -- src/gui/TrackRenderMenu.cpp > fix.patch` EXIT 0, `git apply -R fix.patch` EXIT 0,
  rebuild EXIT 0, `ctest` EXIT **8** (`test-5-red-4b.log`), `git apply fix.patch` EXIT 0,
  rebuild EXIT 0, `ctest` EXIT **0** (`test-6-green-4b.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** The seam is the fake
  render child (`argv[1] == "render"`, writing a 2 s WAV — the seam
  `tests/src/core/ControlRenderJobTest.cpp` already uses) and the queue's own state read back
  through `render.queue_report`; the job's completion is that child's exit, not a delay. The
  first case asserts before any event processing, so it cannot depend on timing at all. The
  only clocks are the two bounded loops (15 s per job, 10 s drain) which turn a hang into a
  failure instead of a pass.
- **The fix is at the cause and complete: every caller and sibling checked.** Cause:
  `src/gui/TrackRenderMenu.cpp:81-84` now queues `bounce_land` (was `render.queue_add`/
  `bounce`, whose apply step is a no-op — `ControlCommandsRenderBounce.cpp:325`). Siblings
  unchanged and still consistent: the shell Render submenu's "Bounce to New Track"
  (`ShellCommandMenus.cpp:285`) already used `bounce_land`, and its render-only "Bounce in
  Place" (`:287`) is a separate entry in a menu that offers both; `bounce.in_place`,
  `bounce.land`, `freeze.track`, `flatten` and `range_bounce` are untouched. The track menu's
  item data (the legacy verb `bounce.in_place`, `TrackRenderMenu.cpp:70,172`) is kept as the
  entry's identifier so the existing `TrackRenderMenuTest::theMenusOfferTheRightItems` contract
  and its refusal case still hold; what the entry *runs* is the landing job.
- **No collateral damage.** Only `src/gui/TrackRenderMenu.cpp` changed in product code; no
  command, argument schema, save format, undo class, engine, render or audio-path code. The
  output-only verb keeps its exact contract for agents and for the shell menu, and old
  projects load as before (nothing about the project format is touched). The added test-only
  wait does not reject anything: it waits for the queue to be idle, which every legitimate
  job reaches. Undo stays one honest step (`applyBounceLand`'s single `addUndoStep`, merged
  into one journal step by `closeBounceEdit`/`recordBounceEdit` (`src/core/RenderQueueBounce.cpp:86-104`); asserted by the new case and by
  `ControlRenderJobTest::regionFreezeAndBounceLandApplyAndUndoOnce`).
- **Not ALREADY-FIXED / not FALSE-POSITIVE**, so that item does not apply. For the record:
  the behaviour was not already fixed (RED above), and the output-only render is not a
  declared product contract for this *menu label* — the verb's own description says
  `bounce.land` is the in-place bounce `(ControlCommandsBounceLand.cpp:119-125)`, while the
  sweep's expectation is "a new audio clip or track holds the bounced audio".
- **Nothing new runs on the audio thread.** The diff is GUI-dispatch code (`queueTrackRender`,
  main thread) plus a test; no `processImpl`/`playImpl`/render-period code is touched, nothing
  allocates, locks, waits or logs per period, and no control command was added (the
  ControlCommandsSnapshot canary is untouched — `gates-1.log` PASS).
- **Real user path and agent path.** User: right-click the track → Bounce in place → the audio
  appears on a new track and one Undo removes it (GUI harness, 13/13 checks, EXIT 0, and the
  menu click itself in `RenderMenuQueueTest`). Agent: `render.queue_bounce`
  `{operation: "bounce_land", track}` is the same job the menu now sends, unchanged in shape;
  `bounce.land` still answers the synchronous compatibility reply. Edge cases tried: a frozen
  source (the sweep's repro), a refused/empty source (the existing `TrackRenderMenuTest` refusal
  case still passes), and the queue's own idle/drain behaviour after a cancel.

## Other findings (not fixed here)

- `src/core/ControlCommandsFreeze.cpp:312` still says "The track menu's Bounce in place runs it"
  of `bounce.in_place`, which this fix makes false. Editing a command description means
  regenerating `tools/mcp-zene-control/zene_control/commands_snapshot.json` (its entry carries
  the description), which the brief puts out of scope for a bug fix; the sentence (and the
  `KNOWN-LIMITATIONS.md:1095-1098` parenthetical that repeats it) should be corrected in a docs
  change that regenerates the snapshot.
- `src/gui/shell/ShellCommandMenus.cpp:287`'s "Bounce in Place" entry is the output-only render,
  while the track menu's identically labelled entry now lands audio. Two entries with one label
  and different results is a naming question for the UI owner (the shell menu also carries
  "Bounce to New Track" at `:285`); this fix deliberately changes no other menu.
- `src/gui/tracks/TrackOperationsWidget.cpp:493` comments "(freeze.* / bounce.in_place)" for a
  menu whose entries queue `render.queue_bounce`; stale since cluster 917.
- `RenderQueue::clearFinished` (`src/core/RenderQueue.cpp:540-548`) keeps a cancelled job whose
  id is still the queue's current one until it reports, so a `render.queue_clear` issued right
  after a cancel can leave that record behind. My test's drain now waits for the queue to be
  idle; the queue behaviour itself is pre-existing and out of scope.
