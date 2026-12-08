ALREADY-FIXED

## Verdict: ALREADY-FIXED on this branch

The finding (historical line `src/tracks/TrackFolder.cpp:576`,
`loadTrackSpecificSettings`) described a routing-folder copy adopting the
original folder's `mixch`/`prevch`, so two live folders owned one mixer
channel and deleting the copy deleted the original's strip. That exact
defect is already fixed in this tree by commit `1a4ac87a7a`
("cluster new-p17-193: a copied folder owns no channel of the original"),
verified an ancestor of HEAD this session
(`git merge-base --is-ancestor 1a4ac87a7a HEAD` EXIT=0), with its report at
`docs/qwen-fixes-2026-10/cluster-new-p17-193.md` and its regression tests
in `tests/src/core/TrackFolderTest.cpp`.

## File:line evidence (this tree, read this session)

- `src/tracks/TrackFolder.cpp:702-707` — `loadTrackSpecificSettings`
  resets the routing half for a copy payload:
  `if( !ProjectIds::isDocumentElement( element ) ) { m_mode = Mode::Group;
  m_mixerChannel = -1; m_savedChildChannels.clear(); }`.
  The contract is stated at `:680-689`: `mixch` names the source folder's
  strip and `prevch` names its children; a copy has none of its own.
- `src/tracks/TrackFolder.cpp:168-173` — `~TrackFolder` only deletes
  `m_mixerChannel` when `> 0` and in range, then sets it to `-1`. A copy
  now records `-1`, so deleting a clone cannot call `deleteChannel()` on
  the original's channel.
- `src/core/ProjectIds.cpp:103-112` — copy containers include
  `clonedtrack` and `dnddata`; `:251-264` `isDocumentElement` walks
  ancestors and returns false for those wrappers.
- Clone path: `src/core/Track.cpp:642-652` `Track::clone()` saves into a
  `<clonedtrack>` element and re-creates via `Track::create`.
- Ctrl-drag paths: `src/gui/tracks/TrackGrip.cpp:86-87` writes a
  `DragNDropData` (`dnddata`) payload; `src/gui/editors/TrackContainerView.cpp:649`
  re-creates the dropped copy with `Track::create`, and
  `src/gui/tracks/TrackView.cpp:439` restores a folder-row drop with
  `restoreState`. Both payloads are copy containers, so both take the
  reset above — there is no second, unguarded entry into the same loader
  for the paths named in the finding.
- Document paths are unchanged by design: project/journal/snapshot
  elements are not copy containers, so a saved routing folder still
  adopts its `mixch` on load (`:697-701`), and the undo-restore path
  re-allocates via `ensureRoutingChannel`
  (`src/core/ControlStructuralSupport.cpp:292`,
  `src/tracks/TrackFolder.cpp:575`). No product file was changed by this
  unit, so old projects load exactly as before this unit.

## Commands run this session (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-283.r1/logs`)

| Command | Log | Result |
| --- | --- | --- |
| `git merge-base --is-ancestor 1a4ac87a7a HEAD; echo EXIT=$?` | (shell) | EXIT=0 |
| `cmake --build build --target TrackFolderTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` | `build-1.log` | EXIT=0 |
| `ctest -R '^TrackFolderTest$' --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?` (from `build/tests`) | `test-1.log` | EXIT=0 — `1/1 Test #472: TrackFolderTest ... Passed` |
| `./TrackFolderTest aClonedRoutingFolderClaimsNoChannelOfTheOriginal aCtrlDragCopyOfARoutingFolderClaimsNoChannelOfTheOriginal aRoutingFolderDroppedOnAnotherRowClaimsNoChannelOfTheOriginal > .../logs/test-2.log 2>&1; echo EXIT=$?` (from `build/tests`) | `test-2.log` | EXIT=0 — `Totals: 5 passed, 0 failed`; all three copy-path slots PASS |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1; echo EXIT=$?` | `gates-1.log` | EXIT=0 — `RESULT: PASS`, all eight rows PASS |
| Negative control: temporarily removed only the `:702-707` reset block, rebuilt (`build-2-reverted.log` EXIT=0), then ran the three slots (`./TrackFolderTest <three slots>` from `build/tests`) | `test-3-reverted.log` | **EXIT=3** — `Totals: 2 passed, 3 failed`; each slot fails on `mixerChannel() != channel` at `TrackFolderTest.cpp:1164,1208,1250` |
| Restored the block byte-identically (`git diff -- src/tracks/TrackFolder.cpp` empty, EXIT=0), rebuilt (`build-3-restored.log` EXIT=0), reran the three slots | `test-4-restored.log` | EXIT=0 — `Totals: 5 passed, 0 failed` |
| Full suite after restore: `ctest -R '^TrackFolderTest$' --output-on-failure` (from `build/tests`) | `test-5-restored-ctest.log` | EXIT=0 — `1/1 Test #472: TrackFolderTest ... Passed` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p12-283 > .../logs/submit-1.log 2>&1; echo EXIT=$?` (before the report commit) | `submit-1.log` | EXIT=1 — only FAILs were "nothing committed since the base" and "working tree clean" (the uncommitted report itself); gates PASS, report PASS, tests PASS; five ASK items answered in Self-check below |

The three slots are the regression tests landed with the original fix:
`tests/src/core/TrackFolderTest.cpp:1148`
(`aClonedRoutingFolderClaimsNoChannelOfTheOriginal` — asserts the clone's
`mixerChannel()` is `-1`, not routing, channel count unchanged, and that
deleting the clone leaves the original routing on its channel),
`:1185` (Ctrl-drag `<dnddata>` copy via `Track::create`), and `:1226`
(folder-row drop via `restoreState`). They are deterministic (no timers,
sleeps or threads; oracles are `mixerChannel()`, `Mixer::numChannels()`
and the original folder's routing/channel after `control::removeTrack`)
and they pass on this branch as built (`test-2.log` EXIT=0). A negative
control was also run this unit: with only the `:702-707` reset block
temporarily removed the three slots FAIL (`test-3-reverted.log` EXIT=3,
assertions at `TrackFolderTest.cpp:1164,1208,1250`), and with it restored
byte-identically (`git diff` empty) they PASS (`test-4-restored.log`
EXIT=0). No product change is submitted by this unit — the block was
restored exactly — the verdict is that the earlier fix is present,
together with the tests that guard it.

## Self-check

1. **Verdict backed by evidence:** ALREADY-FIXED, citing the in-tree fix
   at `src/tracks/TrackFolder.cpp:702-707`, its copy-container seam at
   `src/core/ProjectIds.cpp:103-112` and `:251-264`, the destructor guard
   at `src/tracks/TrackFolder.cpp:168-173`, and ancestor commit
   `1a4ac87a7a` (merge-base EXIT=0).
2. **The regression test FAILS with the product change reverted and
   PASSES with it (exit codes):** this unit submits no product change, but
   the in-tree guard was negative-controlled here — block removed,
   rebuilt (`build-2-reverted.log` EXIT=0), three slots run:
   `test-3-reverted.log` **EXIT=3** (`Totals: 2 passed, 3 failed`, at
   `TrackFolderTest.cpp:1164,1208,1250`). Block restored byte-identically
   (`git diff` empty), rebuilt (`build-3-restored.log` EXIT=0), slots:
   `test-4-restored.log` EXIT=0 (`Totals: 5 passed, 0 failed`); full
   ctest `test-5-restored-ctest.log` EXIT=0. Deterministic: no
   wall-clock, sleeps, threads or races — the seams are the real object
   paths (`Track::clone()`, a `DragNDropData` payload read back through
   `Track::create`/`restoreState`) and oracles are `mixerChannel()`,
   `Mixer::numChannels()` and the original's routing state after the
   copy is removed. This unit adds no new test because the guarding
   tests are already in the tree (`TrackFolderTest.cpp:1148,1185,1226`)
   and were just proved to catch the defect both ways.
3. **Fix complete / siblings checked:** clone (`<clonedtrack>`, Track.cpp:642),
   Ctrl-drag create (`<dnddata>`, TrackContainerView.cpp:649), and
   folder-row restore (`<dnddata>`, TrackView.cpp:439) all route through
   `loadTrackSpecificSettings` with a copy-container ancestor and all take
   the reset; document loads (project, journal, snapshot) are unaffected.
4. **No collateral damage:** zero product files changed in this unit
   (`git status` clean apart from this report); behaviour, saved-data
   loading, realtime/undo behaviour are exactly the in-tree behaviour
   verified by the passing suite and gates.
5. **ALREADY-FIXED evidence (the ASK for this verdict):**
   `src/tracks/TrackFolder.cpp:702-707` (the copy reset),
   `src/core/ProjectIds.cpp:103-112,251-264` (copy-container seam),
   `src/tracks/TrackFolder.cpp:168-173` (destructor therefore deletes
   nothing for a copy), ancestor fix commit `1a4ac87a7a`
   (merge-base EXIT=0), and the green three-slot run (`test-2.log`
   EXIT=0) plus negative control (`test-3-reverted.log` EXIT=3 ->
   `test-4-restored.log` EXIT=0).
6. **Gates:** `feature_check.py` EXIT=0, `RESULT: PASS` (`gates-1.log`).
   `submit_check.py` before this report was committed:
   `submit-1.log` EXIT=1 with only the two pre-commit FAILs (nothing
   committed yet; tree held only this report) — gates, report and
   tests all PASS there; it is rerun after the commit as the final check.

## Other findings

- Pre-existing, not this finding, and unchanged here:
  `project.copy_tracks`/`project.paste_tracks`/`project.import_tracks`
  transplant handling (`src/core/ControlCommandsImportTracks.cpp:93`
  `detach()` zeroes every `mixch`; folder channels are not remapped by
  `choosesItsChannel` in `src/core/ControlProjectTransplantChannels.cpp:222-226`),
  so a pasted/imported routing folder can come in routing on channel 0
  (the master). That does not duplicate ownership of the source's
  channel (the destructor only deletes channels `> 0`), and it was
  already recorded as an other-finding in `cluster-new-p17-193.md`.
  Not fixed in this unit.
