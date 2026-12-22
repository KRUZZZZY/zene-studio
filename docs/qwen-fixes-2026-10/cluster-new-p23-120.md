FIXED

# cluster new-p23-120: retired channel/clip section pointers are not cleared

## Verdict
REAL, fixed. `InspectorPanel::retireSection` cleared only the track-section raw
pointers (`m_name`/`m_mute`/`m_solo`); the channel/clip `QPointer` caches
(`m_channelName`, `m_clipName`, `m_noteCount`) stayed non-null until the deferred
`deleteLater` ran, so a synchronous `rebuild()` -> `syncToggles()` ->
`syncChannelName()` in the same call stack wrote to a retired widget.

## Evidence (current code, this session)
- `src/gui/shell/InspectorSections.cpp:100-117` (before fix): `retireSection()`
  removed/hid/`deleteLater()`d the widget and pruned `m_liveFields`, but its only
  member nulling was the `m_name` block; `m_channelName`/`m_clipName`/`m_noteCount`
  were never cleared there.
- `include/InspectorPanel.h:130-133`: `m_name`/`m_mute`/`m_solo` are raw pointers;
  `m_channelName` (`QPointer<QLineEdit>`), `m_clipName` and `m_noteCount`
  (`QPointer<QLabel>`) are the omitted members.
- `src/gui/shell/InspectorSections.cpp:226-231` (before fix numbering):
  `syncChannelName()` dereferences `m_channelName` with no selection guard.
- `src/gui/shell/InspectorSections.cpp:186`: `rebuild()` ends with synchronous
  `syncToggles()`; `src/gui/shell/InspectorPanel.cpp:483-484` calls
  `syncClipLabels()` and `syncChannelName()` from it. Retire-without-replacement
  paths: `InspectorSections.cpp:177` (empty branch), `:192`
  (`placeTrackAndClip()`), `:166-167`, `:139` (`dropContent()`).
- Makers overwrite on true replacement, masking the bug there:
  `InspectorPanel.cpp:408` (`m_clipName`), `:414` (`m_noteCount`), `:456`
  (`m_channelName`). On retire-without-replacement they do not.
- `syncClipLabels()` (`InspectorSections.cpp:212`) is currently masked by the
  `m_clip.isNull()` guard; the channel half has no equivalent guard. The fix
  clears all three pointers on the same retire path for consistency.
- Siblings checked: `placeSection()` (`InspectorSections.cpp:126`) retires before
  `make()` assigns successor pointers, so nulling cannot clobber a successor;
  the destroyed-lambda successor guard at `InspectorPanel.cpp:448-449` is
  preserved by the per-pointer ancestor check (a successor is a sibling, not a
  descendant); `window.select` (`ControlCommandsSelection.cpp:109`) calls
  `inspector->rebuild()` synchronously — another same-stack retire-then-sync path.

## Fix
`src/gui/shell/InspectorSections.cpp`: a file-local template helper
`clearIfRetired(QPointer<T>&, QWidget*)` (in the existing anonymous namespace,
next to `focusWithin`/`trackKey`) nulls a cached field when the retired widget
is its ancestor; `retireSection()` calls it for `m_channelName`, `m_clipName`
and `m_noteCount` after the existing `m_name` block (following the
`m_liveFields` precedent at the same site):

```cpp
clearIfRetired(m_channelName, widget);
clearIfRetired(m_clipName, widget);
clearIfRetired(m_noteCount, widget);
```

Each pointer is checked independently (not gated on `m_name`, which channel/clip
sections do not contain). The helper form keeps `retireSection`'s cyclomatic
complexity at/below the gate (an inline three-branch version measured CCN 11 at
`submit_check.py` — see Self-check); behaviour is identical. No header change:
members were already `QPointer`, so the helper's `slot = nullptr` matches the
existing pattern. GUI-thread only; no realtime/undo/command impact (`setText()`
on the retired widget emits no `editingFinished`, so no command path is
involved). No behaviour outside the bug changes: successor sections are
siblings and are unaffected.

## Regression test
`tests/src/gui/DevicePanelTest.cpp`: `theRetiredChannelSectionIsNotSynced()`
(new test, inserted before `theInspectorRejectsAnOverflowingSelectedNoteStart`).
Deterministic, no sleeps/races: creates a channel, selects it, captures the
"Channel name" `QLineEdit` in a `QPointer`, sets its text to "Retired text",
selects a track (`setTrack` clears the channel per `ShellSelection.cpp:132-133`)
and rebuilds without `processEvents()` (so `deleteLater` is still pending),
renames `mixerChannel->m_name` directly to "Renamed elsewhere", rebuilds again
still without `processEvents()`, and asserts the retired field still reads
"Retired text". `processEvents()` follows only for cleanup.

- RED (no fix): `FAIL! ... Compared values are not the same / Actual
  (retired->text()): "Renamed elsewhere" / Expected: "Retired text"` —
  `logs/test-red-1.log`, `logs/test-red-2.log` (the latter after tightening the
  test to hold the widget in a `QPointer` and drop the intermediate
  `processEvents()`).
- GREEN (with fix): `DevicePanelTest` passed — `logs/test-green-1.log`,
  `logs/test-green-2.log`, and again after the complexity refactor (helper form)
  in `logs/test-green-3.log`/`logs/test-green-4.log`.
- 4b proof (final form): `git diff b0a1ed68b -- src/gui/shell/InspectorSections.cpp >
  logs/fix-full.patch` (EXIT=0), `git apply -R .../fix-full.patch` (EXIT=0),
  rebuild EXIT=0 (`build-revert-3.log`), ctest EXIT=8 (`logs/test-revert-3.log`,
  FAIL — retired text overwritten to "Renamed elsewhere"); `git apply
  .../fix-full.patch` (EXIT=0), rebuild EXIT=0 (`build-green-4.log`), ctest
  EXIT=0 (`logs/test-green-4.log`). An earlier inline-form 4b with the same
  outcome is in `logs/test-revert-1.log`/`logs/test-green-2.log` (patch
  `fix.patch`, sha256 `05b1fead0a78cb2e30efa43f2a59b13a2cfa6b2db1e7c214a4d84c9a5d7ff18a`);
  one revert-build attempt in that round failed with EXIT=1 only because
  `cmake --build build` was run from inside `build/tests` (".../build/tests/build
  is not a directory") — a wrong-directory error, not a test result, superseded
  by the rerun. Final `fix-full.patch` sha256:
  `0520ac24312a7ea654048d2b1105ac5bc2a0fe0ba885353d3e00fcf9644707bb`.

## Commands run (EXIT codes)
All logs under `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-120.r1/logs/`.
- `cmake --build build --target DevicePanelTest -j4` (RED builds): EXIT=0
  (`build-red-1.log`, `build-red-2.log`)
- `ctest -R '^DevicePanelTest$' --output-on-failure` from `build/tests` (RED):
  EXIT=8 (`test-red-1.log`, `test-red-2.log`)
- `cmake --build build --target DevicePanelTest zene -j4` (GREEN): EXIT=0
  (`build-green-1.log`, `build-green-2.log`)
- `ctest -R '^DevicePanelTest$' --output-on-failure` from `build/tests` (GREEN):
  EXIT=0 (`test-green-1.log`, `test-green-2.log`)
- 4b (final form): `git diff b0a1ed68b` EXIT=0, `git apply -R fix-full.patch`
  EXIT=0, rebuild EXIT=0, ctest EXIT=8 (`test-revert-3.log`); `git apply
  fix-full.patch` EXIT=0, rebuild EXIT=0, ctest EXIT=0 (`test-green-4.log`).
  (Earlier inline-form round: `test-revert-1.log` EXIT=8, `test-green-2.log`
  EXIT=0.)
- Gates: `python3 .../qwen/feature_check.py <worktree>` EXIT=0, RESULT: PASS
  (`gates-1.log`, re-run identically as `gates-2.log`/`gates-3.log` after the
  complexity refactor): fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures PASS;
  complexity and file-length PASS ("no new item in your files"). Base noted in
  output: `b0a1ed68b`.
- GUI harness (r1, retained for context): `QT_QPA_PLATFORM=offscreen python3 drive_inspector.py
  ./build/zene <logs>` EXIT=0 (`gui-drive-1.log`, `gui-drive-2.log`). First drive
  selected only a track; second drive selects channel `ch-1`
  (`window.select channel=ch-1` -> inspector sections `['channel']`), then the
  track (`window.select track=trk-9` -> inspector sections `['track']`,
  channel `''`), exercising the retire-without-replacement path in the real app
  through `window.select`'s synchronous `rebuild()`. Screenshot
  `logs/inspector-after-channel-retire.png` sha256
  `1db088001d13a71a459b86cc04f2c10cd3614aabb27082e637874673fcc59b7d` (opened and
  checked: Inspector shows only TRACK "Keys" with Mute/Solo — no stale channel
  section). **Reviewer finding (r2): this visible state is identical with and
  without the fix** (the retired section is hidden before deferred deletion),
  so it does not demonstrate the changed behaviour. Superseded by the
  distinguishing captures below.
- Distinguishing GUI evidence (r2): the regression test now also captures the
  retired field itself before `deleteLater` runs. `retireSection` hides the
  section (`InspectorSections.cpp:113` — removeWidget/hide/deleteLater), so the
  helper `retiredChannelFieldImage()` (`DevicePanelTest.cpp:194-207`) promotes
  the retired `QLineEdit` to its own window, shows it, and grabs it; the PNG is
  written only when `ZENE_RETIRED_FIELD_PNG` is set (capture runs before the
  `QCOMPARE`, so the unfixed build records its overwritten field too).
  - Fixed build: `ZENE_RETIRED_FIELD_PNG=.../retired-field-fixed2.png ctest
    -R '^DevicePanelTest$'` EXIT=0 (`test-5.log`); image sha256
    `dfc1ece89fe2b4e261602dd6c64a5cea6a09a32774c1ad28bce22da70e9c6aa9` —
    opened and checked: field reads **"Retired text"**.
  - Unfixed build (product change reverted via `fix.patch`): same command
    EXIT=8 (`test-4.log`); image `retired-field-unfixed.png` sha256
    `93151ec04c3bb57211fed3757500f12303f00274c647e833301f6f16a359cc58` —
    opened and checked: field reads **"Renamed elsewhere"**.
  - Plain run without the env var: EXIT=0 (`test-6.log`), so the capture seam
    never affects the normal test.
  - One intermediate capture attempt crashed (`test-1.log`, SIGSEGV in
    `QWidget::grab` after reparenting to a stack host with a null window);
    replaced by the promote-to-window approach above and re-verified RED/GREEN.
  All r2 logs under `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-120.r2/logs/`.

## Self-check
Answers to `submit_check.py`'s ASK items (its first run also FAILed on
complexity — `NEW: ... retireSection@100-120 ... (CCN 11)` — fixed by the
`clearIfRetired` helper form above; re-run below):

- The regression test FAILS with the product change reverted and PASSES with it:
  Yes. R1: `git apply -R fix-full.patch` -> ctest EXIT=8 (`logs/test-revert-3.log`,
  "Renamed elsewhere" vs "Retired text"); `git apply fix-full.patch` -> ctest
  EXIT=0 (`logs/test-green-4.log`). R2 re-proven with the capture seam:
  `git apply -R fix.patch` -> ctest EXIT=8 (`r2/logs/test-4.log`); `git apply
  fix.patch` -> ctest EXIT=0 (`r2/logs/test-5.log`), plain run EXIT=0
  (`r2/logs/test-6.log`).
- Deterministic, no wall-clock/sleeps/races: Yes. The test holds the retired
  widget in a `QPointer` and deliberately does **not** call `processEvents()`
  between retire and assert (the seam is the pending `deleteLater` queue
  itself); the "elsewhere" rename is a direct field write
  (`mixerChannel->m_name = ...`), no timers. `processEvents()` appears only
  before capture and after the assert for cleanup.
- Fix at the cause, complete: Yes. `retireSection()` is the single retire path
  for all four slots (`dropContent` `:139`, `rebuild` branches, `placeTrackAndClip`,
  track/clip/channel destroyed lambdas, `placeSection`); all three omitted
  pointers (`m_channelName`, `m_clipName`, `m_noteCount`) are now cleared there
  with per-pointer ancestor checks via `clearIfRetired`. Successor protection:
  `placeSection` retires before `make()` assigns successor pointers, and a
  successor is a sibling (not a descendant), so the ancestor check never clears
  a live successor — preserves the `InspectorPanel.cpp:448-449` destroyed-lambda
  guard's intent.
- No collateral damage: Yes. No project/save-format, undo, or command surface
  touched; no new control commands; GUI-thread only, nothing on the audio
  thread allocates/locks/logs. The change adds no limit or check that could
  reject legitimate callers (it only nulls pointers into an already-retired
  subtree). Full `DevicePanelTest` family passes (EXIT=0, `test-green-4.log`);
  `zene` rebuilt EXIT=0 (`build-green-4.log`).
- ALREADY-FIXED/FALSE-POSITIVE contract item: N/A — verdict is FIXED (REAL).
- REAL with evidence: RED shows the retired field overwritten before the fix
  (`test-red-2.log`), GREEN after (`test-green-4.log`); code sites cited above
  were read this session.
- Registration: no new product file, no header change (final form) — the changed
  file `src/gui/shell/InspectorSections.cpp` was already registered
  (feature_check fork-sources/all-sources-reproduce PASS, EXIT=0). Test file
  already listed in `tests/CMakeLists.txt`.
- Screenshot (r2, distinguishing): the r1 main-window capture is retained but
  no longer claimed as proof — by construction it looks identical fixed/unfixed
  (hidden retired widget, `InspectorSections.cpp:113`). The proof captures are
  the retired field's own grabs under `ZENE_RETIRED_FIELD_PNG` (see Distinguishing
  GUI evidence): fixed = "Retired text", unfixed = "Renamed elsewhere", both
  opened and read this session. The driven sequence is the test's synchronous
  retire-then-rename-then-rebuild before `processEvents()` — exactly the
  deferred-deletion interval `retireSection` creates — so the observable result
  (the retired field's text) differs between the builds.
- Gates: `feature_check.py` EXIT=0, RESULT: PASS (`gates-1.log`, `gates-3.log`).
- `submit_check.py`: first run EXIT=1 with one FAIL (complexity CCN 11 on
  `retireSection`) — addressed by the helper refactor and re-proven above
  (gates-3 PASS, RED/GREEN re-run). Re-run after this amend: see session log
  `logs/submit-check-2.log`.
- Local TSan does not run on this box: the fix is GUI-thread-only pointer
  nulling inside an existing GUI-thread function; no new cross-thread path.

## Other findings
None. (The clip-label half is masked by the `m_clip` guard today, per the scout
brief; it is fixed on the same retire path regardless, for consistency.)
