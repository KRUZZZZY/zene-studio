FALSE-POSITIVE

`control::removeTrack` deletes the track on every branch. The branch the finding calls a leak hands the
delete to `TrackContainerView::deleteTrackView()`, and that function deletes the track itself
(`delete t;`). The `return` after it is the product's own order, and the finding's suggested
"delete the track after removing its view" would be a use-after-free: it would `delete` an object
`deleteTrackView` had already freed.

## Evidence (code)

- `src/core/ControlEditSupport.cpp:462-472` is the whole function. `:466` is the no-editor branch
  (`delete track;`), `:469` is the view branch (`editor->deleteTrackView(view); return;`) and `:471`
  is the no-view fallthrough (`delete track;`). Every branch deletes the track exactly once.
- `src/gui/editors/TrackContainerView.cpp:475-486` is `TrackContainerView::deleteTrackView`:
  `:479` takes `Track* t = _tv->getTrack();`, `:480` `removeTrackView( _tv );`, `:481` `delete _tv;`,
  then `:484` `delete t;`. So the call at `ControlEditSupport.cpp:469` deletes the track.
- That call really is `TrackContainerView::deleteTrackView`: `m_editor` is a `SongEditor*`
  (`include/SongEditor.h:194`), `class SongEditor : public TrackContainerView` (`include/SongEditor.h:56`),
  the function is declared once (`include/TrackContainerView.h:161`) and nothing in `include/` or
  `src/gui/` overrides or shadows it.
- `src/core/Track.cpp:417-446` is `~Track()`: `:444` calls `m_trackContainer->removeTrack( this );`,
  and `src/core/TrackContainer.cpp:336` is that function, which erases the pointer at `:350`
  (`m_tracks.erase(it);`). `include/TrackContainer.h:79` declares it non-virtual and `Song` does not
  override it. The model therefore leaves the song's track list as part of the delete.
- The GUI's own delete button takes the same route: `src/gui/tracks/TrackOperationsWidget.cpp:239`
  queues `container->deleteTrackView( scheduled.data() );` - the same `delete t` - so the agent path
  and the human path end in one deletion.
- The intended contract says the same: `include/ControlEdit.h:150-153` - "Removes `track` the way
  the product does: the view first ..., then the track. A guiless instance has no view and deletes
  the track."

## Evidence (executed, this session)

1. **The real application, over the control socket** (`logs/probe-1-gui-track-remove.log`). The
   built `zene` was started offscreen, `track.add` made `trk-9`, `track.remove` ran on it, and the
   song was read back with `arrangement.get_state`:
   `"track count before": 5`, `"track count after": 4`, `"victim still in the song": false`,
   reply `{"removed": "trk-9", "track_count": 4, "index": 4, "lanes_removed": 0}`; one `control.undo`
   restored it (`"victim restored by one undo": true`, count back to 5). `PROBE: PASS`, `EXIT=0`.
2. **A GUI test that asserts the view branch is the one that runs**
   (`logs/test-3-probe-single-method.log`). A temporary probe method (written for this
   investigation, reverted before the commit - `git status` is clean and no test file changed) added a
   sample track, asserted its `TrackView` was in `getGUI()->songEditor()->m_editor->trackViews()`
   (the exact list and expression `ControlEditSupport.cpp:464-469` uses), ran `track.remove` through
   `ControlRegistry`, and checked the reply's `track_count`, `Engine::getSong()->tracks().size()`,
   the absence of the track and of any view pointing at it, and that one `control.undo` restored it.
   Result: `PASS   : TrackAddRoutingTest::probeTrackRemoveWithAView()`,
   `Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted`, `EXIT=0`. The probe passes on the
   **unmodified** product code, which is the finding's own falsification.
3. The existing GUI transcript `ControlUndoStructuralTranscript` drives the same command end to end,
   but it is red on this box at a later, unrelated check - `FAIL: plugin.load returned no instance id`
   (no loadable effect module), `EXIT=8` (`logs/test-5-existing-transcript-exit.log`). It aborts
   before it prints its collected checks, so it is not evidence either way here.

## Test matrix

| Path | How it is covered |
| --- | --- |
| Normal path: a track whose view exists | run for real (evidence 2, which asserts the view exists) and over the socket (evidence 1) |
| No view yet (the view is created a turn later) | `ControlEditSupport.cpp:471` `delete track` - the same delete, no separate state |
| Headless (`getGUI() == nullptr`) | `ControlEditSupport.cpp:466` `delete track`; existing core tests call `control::removeTrack` headlessly (`tests/src/core/ImportTrackIoTest.cpp:146`, `MidiReconnectTest.cpp:403`, `TrackFolderTest.cpp:947`, `AutomationLaneChildrenTest.cpp:226`) |
| Failure: unknown track | refused before this function (`src/core/ControlCommandsArrangement.cpp:301-308`), so `removeTrack` is not reached |
| Exhaustion / reconfiguration | none: the function has no limit, no allocation and no configuration |
| Undo | the inverse is recorded before the delete (`ControlCommandsArrangement.cpp:341-343`); one undo restored the track in evidence 1 and 2 |
| Audio thread | no product change, so nothing was added there; the delete path holds the engine change lock as it already did (`TrackContainerView.cpp:483-484`) |
| Supported-platform build | no code change, so no platform-specific build requirement applies |

Callers of `control::removeTrack` checked: `src/core/ControlCommandsArrangement.cpp:235` (the undo
step of `track.add`), `:270` (the one-line wrapper), `:346` (the `track.remove` handler),
`src/core/ControlAutomationSupport.cpp:495`, `src/core/ControlCommandsAafImport.cpp:241` and
`src/core/ControlCommandsRenderBounce.cpp:217`. All reach the same function, which always deletes.

## Commands and exit codes

Every log is a numbered file in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-41.r1/logs`.
The worktree is `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-41`.

| What | Command | EXIT | Log |
| --- | --- | --- | --- |
| Build the probe test target | `cmake --build build --target TrackAddRoutingTest -j4` | 0 | `build-1-probe.log` |
| Probe, whole test binary | `cd build/tests && ctest -R '^TrackAddRoutingTest$' --output-on-failure` | 0 | `test-2-probe-gui-view-branch.log` |
| Probe, the one method | `cd build/tests && QT_QPA_PLATFORM=offscreen ./TrackAddRoutingTest probeTrackRemoveWithAView` | 0 | `test-3-probe-single-method.log` |
| Real app, socket probe | `TMPDIR=<run>/tmp QT_QPA_PLATFORM=offscreen python3 logs/probe_track_remove.py build/zene` | 0 | `probe-1-gui-track-remove.log` |
| Existing transcript (unrelated red) | `cd build/tests && ctest -R ControlUndoStructuralTranscript --output-on-failure` | 8 | `test-5-existing-transcript-exit.log` |
| Headless sibling test (not built here) | `cd build/tests && ctest -R '^AutomationLaneChildrenTest$' --output-on-failure` | 8 (Not Run: no such executable) | `test-4-headless-track-remove.log` |
| Gates, before the commit | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1-feature-check-precommit.log` |
| Gates, on the committed tree (commit `e2383743b6`) | the same command | 0 | `gates-2-feature-check-final.log` |
| Probe reverted | `git checkout -- tests/src/gui/TrackAddRoutingTest.cpp` | 0 | - |
| Reverted file rebuilt | `cmake --build build --target TrackAddRoutingTest -j4` | 0 | `build-2-revert.log` |
| Restored file, whole test binary | `cd build/tests && ctest -R '^TrackAddRoutingTest$' --output-on-failure` | 0 | `test-6-after-revert.log` |

The gates table, copied from `gates-2-feature-check-final.log` (the final run; the pre-commit run
printed the same eight PASS rows with `0 changed files`):

```
feature-check kads-new-p17-41 (base 8e48d6bd3, 1 changed files; logs in .../logs/gates-final)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

## Why this is FALSE-POSITIVE and not ALREADY-FIXED

The function was introduced in this form by `3cecfa9ebd` ("A16: the reversibility contract for the
whole agent surface", task #623) and has not changed since (`git log -L :removeTrack:src/core/ControlEditSupport.cpp`
prints that one hunk). `TrackContainerView::deleteTrackView` deleting its track is older than that
and is the documented order (`include/TrackContainer.h:243-246`). So the code has never had the
reported defect; the finding read the `return` as skipping the delete without reading the callee.

## Files committed

- `docs/qwen-fixes-2026-10/cluster-new-p17-41.md` (this report). No product file, test file or
  registration list changed, so no RED/GREEN pair and no step-4b patch exist for this verdict.

## Self-check

- **ASK 1 - regression test fails with the product change reverted, passes with it:** not
  applicable: no product change was made, so there is nothing to revert. The finding's claim is
  refuted by running its own scenario on the unmodified product (evidence 1 and 2, both `EXIT=0`).
- **ASK 2 - deterministic test:** the probes use no sleeps and no wall-clock timing. The socket
  probe uses the tree's own harness, whose waits are bounded and whose readiness is a handshake
  (`tests/control_socket_harness.py`); the GUI probe drives one event-loop turn
  (`QCoreApplication::processEvents()`) to let the queued view be created and asserts the view exists
  before acting.
- **ASK 3 - fix at the cause and complete:** no fix. Every caller of `control::removeTrack` and the
  sibling GUI delete path were walked (see the matrix); all end in one `delete t`.
- **ASK 4 - no collateral damage:** no product, saved-data or registration file changed; old
  projects load exactly as before. The only repository file added is this report. The temporary
  GUI probe was reverted, that file rebuilt (`build-2-revert.log`, `EXIT=0`) and its whole test
  binary re-run (`test-6-after-revert.log`, `EXIT=0`).
- **ASK 5 - FALSE-POSITIVE evidence:** `src/core/ControlEditSupport.cpp:469` calls
  `TrackContainerView::deleteTrackView`, and `src/gui/editors/TrackContainerView.cpp:484` is
  `delete t;`; `src/core/Track.cpp:444` then removes the track from the container
  (`src/core/TrackContainer.cpp:350`). The intended contract is `include/ControlEdit.h:150-153`.
  Executed: `test-3-probe-single-method.log` (`PASS`, `EXIT=0`) and
  `probe-1-gui-track-remove.log` (track count 5 to 4, victim absent, one undo restored it, `EXIT=0`).

## Other findings

- `track.remove` computes its reply's `track_count` arithmetically instead of reading the song back:
  `src/core/ControlCommandsArrangement.cpp:350` is
  `before - 1 - static_cast<int>(lanes.size())`. Today the delete always happens, so the number is
  right; but this is the only sense in which the finding's "reported track count" could ever be
  wrong, and making it a read-back would change a command's result, so it is not touched here.
- `ControlUndoStructuralTranscript` is red on this box for an unrelated reason (no effect module
  loads: `FAIL: plugin.load returned no instance id`, `EXIT=8`). It aborts before printing its
  collected checks, so its `track.remove` checks cannot be read from its output.
