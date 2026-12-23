FIXED

# Cluster 2760-port — Link-create’s advertised inverse does not restore adopted content (port)

## Decision: REAL (unique 2760 delta; on target the link-create inverse was already fixed by 2761)

On target `050/m0-train-84`, `src/core/ControlCommandsClipLink.cpp:171-175` already records
`control.undo` for every link write through `linkJournalTransaction()`, and the four 2761
replay tests in `tests/src/core/ClipLinkPersistenceTest.cpp:332-415` stay in place. The
target's `clip.link_create` inverse therefore already restores a newcomer's adopted notes,
and the added multi-newcomer and existing-group replay tests confirm that on target.

The unique 2760 delta missing on target was in `src/core/ControlCommandsClipLinkState.cpp`:
`clip.link_sync` recorded `control.undo` unconditionally (`transactionPayload(..., "control.undo", ...)`),
even when the sync changed neither notes nor presentation and therefore took no journal
checkpoint. Replaying that recorded inverse invoked `control.undo`, which failed typed
because the top record had no journal step (`no journal step was recorded for this inverse`).
That is a REAL defect in the advertised inverse of a no-op sync.

## Fix (cause and siblings)

- `src/core/ControlCommandsClipLinkState.cpp:65-82`: `checkpointPresentationChanges()` now
  returns whether it actually checkpointed presentation changes (name/colour divergence).
- `src/core/ControlCommandsClipLinkState.cpp:205-227`: captures `presentationChanged`,
  computes `changed = presentationChanged || mirror.written > 0`, records
  `control.undo` with empty args when `changed`, and the replayable no-op
  `clip.link_sync {clip: anchor}` when unchanged. This keeps 2761's checkpoint inverse for
  real content/presentation writes while making a no-op sync's advertised inverse honest.
- Target's `src/core/ControlCommandsClipLink.cpp` (`linkJournalTransaction` used by create,
  remove and make_unique, plus target's `readClipList`/group-id changes) and
  `src/core/ControlReversibilityTableVerbs.cpp` wording were left unchanged, per the
  diagnostic checkpoint.
- No new command, no schema change, no `applies: command` key added (engine undo still uses
  the journal), and no realtime code touched (control handlers only).

## Regression tests (in target's existing `tests/src/core/ClipLinkPersistenceTest.cpp`)

- `aReplayedNoOpSyncInverseSucceeds` (`lines 420-440`): no-op sync records a replayable
  inverse; replay must succeed and leave membership and notes intact. **Fails without the
  fix** (`test-5-reverted.log`, line 433: replay invokes `control.undo` and gets
  `no journal step was recorded for this inverse`), passes with it.
- `aReplayedMultiNewcomerLinkCreateInverseRestoresAllNotes` (`lines 445-468`): create with
  two newcomers; replay restores each newcomer's own key and unlinks all three.
- `aReplayedExistingGroupLinkCreateInverseKeepsTheGroup` (`lines 473-497`): newcomer joins an
  existing pair; replay restores the newcomer and keeps the pre-existing group.
- `aReplayedPresentationOnlySyncInverseRestoresTheName` (`lines 501-525`): presentation-only
  sync takes a checkpoint; replay restores the diverged name and group membership.
- Target's four 2761 replay tests (`lines 332-415`) were kept unchanged.

### Test matrix

- Normal path: no-op sync inverse, divergent-content sync inverse (2761), presentation-only
  sync inverse, multi-newcomer create inverse, existing-group create inverse.
- Failure path: `refusalsAreTypedAndNothingIsHalfWritten` (existing) covers unlinked sync,
  non-MIDI/audio members and malformed membership lists; unchanged and passing.
- Exhaustion/reconfiguration: the change adds no limit, buffer or resource; link-group
  dissolve/rejoin behavior is covered by the existing persistence/ClipLink family tests.
- Audio thread: no process/render path changed; the control handlers run off the audio
  thread and add no realtime allocation, lock, wait or log. No TSan claim made (local TSan
  does not run on this box).
- Supported platforms: only Qt Core JSON/strings and QTest are used; no platform-specific
  API. All product/test files were already registered in `tests/fork-sources.txt`.

## Commands and EXIT codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/2760-port.r3/logs`)

| step | command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target ClipLinkPersistenceTest -j4 > .../build-1-red.log 2>&1` | 0 |
| RED test | `cd build/tests && ctest -R '^ClipLinkPersistenceTest$' --output-on-failure > .../test-1-red.log 2>&1` | 8 (only `aReplayedNoOpSyncInverseSucceeds` failed at line 433) |
| GREEN build | `cmake --build build --target ClipLinkPersistenceTest -j4 > .../build-2-green.log 2>&1` | 0 |
| GREEN test | `cd build/tests && ctest -R '^ClipLinkPersistenceTest$' --output-on-failure > .../test-2-green.log 2>&1` | 0 |
| family build | `cmake --build build --target zene ClipLinkTest ClipLinkPersistenceTest -j4 > .../build-3-family.log 2>&1` | 0 |
| family test (first run) | `cd build/tests && ctest -R 'ClipLink' --output-on-failure > .../test-3-family.log 2>&1` | 8 (3 matched tests were not built yet: "Not Run", no test failure) |
| linked-tests build | `cmake --build build --target MidiClipLinkedNoteToolsUndoTest MidiClipLinkedEditTest MidiClipLinkedTransposeTest -j4 > .../build-4-linked-tests.log 2>&1` | 0 |
| family test | `cd build/tests && ctest -R 'ClipLink\|MidiClipLinked' --output-on-failure > .../test-4-family.log 2>&1` | 0 (5/5 passed) |
| 4b save patch | `git diff -- src/core/ControlCommandsClipLinkState.cpp > .../fix.patch` | 0 |
| 4b revert | `git apply -R .../fix.patch` | 0 |
| 4b reverted build | `cmake --build build --target ClipLinkPersistenceTest -j4 > .../build-5-reverted.log 2>&1` | 0 |
| 4b reverted test | `cd build/tests && ctest -R '^ClipLinkPersistenceTest$' --output-on-failure > .../test-5-reverted.log 2>&1` | 8 (no-op replay fails at line 433) |
| 4b re-apply | `git apply .../fix.patch` | 0 |
| 4b re-applied build | `cmake --build build --target ClipLinkPersistenceTest zene -j4 > .../build-6-reapplied.log 2>&1` | 0 |
| 4b re-applied test | `cd build/tests && ctest -R '^ClipLinkPersistenceTest$' --output-on-failure > .../test-6-reapplied.log 2>&1` | 0 (1/1 passed) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../gates-1.log 2>&1` | 0 |

Gates table (`gates-1.log`):
```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Self-check

- **Regression test fails without the fix and passes with it.** Yes: RED
  `test-1-red.log` EXIT=8 (`aReplayedNoOpSyncInverseSucceeds` failed at
  `ClipLinkPersistenceTest.cpp:433`), GREEN `test-2-green.log` EXIT=0. Procedure 4b
  re-proved both directions this session: `git apply -R fix.patch` EXIT=0,
  `build-5-reverted.log` EXIT=0, `test-5-reverted.log` EXIT=8 (same slot, same line);
  `git apply fix.patch` EXIT=0, `build-6-reapplied.log` EXIT=0, `test-6-reapplied.log`
  EXIT=0.
- **Deterministic.** No wall-clock timing, sleeps, threads or sockets; every step is a
  synchronous `ControlRegistry::invoke` on the surface. Divergence is injected
  deterministically through `ClipLinks::MirroringSuspension` and checked before the command.
- **At the cause and complete.** `checkpointPresentationChanges` reports whether it
  checkpointed; `changed` combines that with `mirror.written > 0`; real writes keep 2761's
  `control.undo` checkpoint inverse, no-op writes record the valid no-op `clip.link_sync`
  inverse with the anchor argument. `clip.link_create`/`link_remove`/`link_make_unique`
  remain target's `linkJournalTransaction` implementation unchanged.
- **No collateral damage.** No serialization or saved-data change, no new limit/check.
  The target's existing `theLinkSurvivesSaveAndReload` and refusal test pass
  (`test-2-green.log`, `test-4-family.log`).
- **Realtime/undo/commands.** No audio-thread path touched; undo stays one honest step
  (journal checkpoint or no-op sync); no new control commands and no schema change.
- **Registration/gates.** Both changed files are already in `tests/fork-sources.txt`
  (`ControlCommandsClipLinkState.cpp:1839`, test source in `tests/CMakeLists.txt:227`);
  `gates-1.log` shows `RESULT: PASS` EXIT=0.

## Other findings

- None.
