FIXED

## new-p22-69 — VERDICT: FIXED (REAL), round 2

Finding: "session.set_slot warp_bpm is unbounded and accepts NaN"
(src/core/ControlCommandsSession.cpp, historical line 197; today line 215).

Round 2 answers the reviewer's three points in order, then repeats the evidence.

### 1. The lower boundary: a tiny positive tempo is now refused

Reviewer: `1e-307` was accepted, `120 / 1e-307 = 1.2e309` overflows, and the bake keeps one frame.

- `src/core/SessionAudioBake.cpp:45` computes `warpSpeed = tempo / slot.warpBpm()`; at
  120 BPM and `warp_bpm 1e-307` that is `1.2e309`, past the double range, i.e. infinite.
- `src/core/SessionAudioBake.cpp:54` — `stretched()` then allocates
  `max(1.0, round(frames / speed))` = `max(1, 0)` = **one frame**. That is the review's
  "one-frame clip", and nothing in the model prevented it, because round 1 only checked
  `bpm > 0.0`.
- The new floor is the engine's own minimum tempo:
  `src/core/ControlCommandsSessionShared.h:243` — `MinWarpBpm = MinTempo` (`Song.h:78`, 10 BPM).
  No session tempo is below it, so a clip "recorded at" less than that could never play at
  its own rate; and `tempo / MinWarpBpm` stays finite and bounded (≤ MaxTempo/10).
- `src/core/ControlCommandsSessionShared.h:242,255-264` — the range is
  `[MinWarpBpm, MaxWarpBpm]` = [10, 4096] BPM: the lower end from the bake, the upper from the
  reader (`sessionSerialization::bpmAttribute`, `src/core/SessionModelPrivate.h:91-97`).

### 2. Old projects: they load, and their cells stay editable

Reviewer: preserve the ability to load **and edit** projects holding previously accepted values
(and the round-1 claim "every accepted value survives reload" was wrong: `warpbpm` is written only
when warp is on, `src/core/SessionClip.cpp:174-177`).

- The reader is untouched, so a saved `warp_bpm` below the floor still loads with its value
  (proved by the clip's own save/restore in the new test, below).
- `src/core/ControlCommandsSessionShared.h:255-264` — `slotWarpBpmValid` now takes the target
  slot and passes the value the cell **already holds**: `if (usable || (isfinite(bpm) && bpm ==
  slot.warpBpm()))`. So the cell's form, which re-sends every field (`SessionCellPlaybackMenuTest`
  drives exactly that), still edits a legacy cell, while a value that is not already there cannot
  be introduced through the command. A correction inside the range is accepted as usual.
- The call site passes the slot: `src/core/ControlCommandsSession.cpp:519`.

### 3. The untracked `Testing/` directory

`git status --porcelain` in the worktree is empty (0 lines) — there is no untracked `Testing/`
at the worktree root now, and none was committed. The only `Testing/` on disk is
`build/Testing/Temporary`, inside the build tree, which git ignores. Evidence: the `git status`
runs in the command table below, and the round-2 close-out check.

### Why the bug is real (round 1 evidence, still the same code)

- `src/core/ControlCommandsSession.cpp:215` — `applySlotShape` wrote
  `args.value("warp_bpm").toDouble()` straight into the slot.
- `include/SessionModel.h:185` — `void setWarpBpm( double bpm ) { m_warpBpm = bpm; }`, a plain
  assignment: no check anywhere on the way in.
- `src/core/ControlSchema.cpp:49` — the schema's `number` type is `value.isDouble()` and nothing
  else; `checkRange` (`:83-101`) only applies a bound the property declares, and `warp_bpm` is a
  bare `numberProperty()` (`src/core/ControlCommandsSession.cpp:503`). NaN/inf/1e-307 are Doubles,
  so the registry's pre-dispatch validation (`src/core/ControlRegistry.cpp:255`) lets them through.
- `src/core/SessionModelPrivate.h:91-97` — the reader keeps only a finite value in (0, 4096] and
  restores 120 otherwise, so a stored 1e30 also came back as a different clip after a reload
  (`warpbpm` persists only when warp is on, `src/core/SessionClip.cpp:174-177`; that is pre-existing
  and unchanged — the round-1 wording "every accepted value survives reload" was wrong, this is
  the corrected statement).
- RED run with the product code untouched (`logs/test-1.log`, EXIT=8):
  `FAIL! aWarpBpmOutsideTheClipsTempoRangeIsRefused() '!reply.ok' returned FALSE.
  (warp_bpm 1e-307 was accepted)` and `FAIL! aLegacyWarpBpmStaysLoadableAndEditable()`.

### The regression (retained, extended)

`tests/src/core/SessionCommandArgsTest.cpp`, all three cases in the area's own file:

- `:459` `aWarpBpmOutsideTheClipsTempoRangeIsRefused` (the round-1 test, kept): accepted
  `{MinTempo, 97.5, 4096}` read back through `session.get_state`; refused
  `{1e-307, 1e-300, 0.5, 1.0, 9.999, nextafter(MinTempo, 0), 0, -120, NaN, +inf, -inf, 1e30,
  4096.5}` as InvalidArgs; the `warp: false` form is refused too; nothing is written, no undo step
  is recorded, and the edit after the refusals is one undo step.
- `:517` `theLowestAcceptedWarpTempoStillBakesAClip` — the boundary through playback: the cell is
  written by `session.set_slot` at `warp_bpm = MinTempo` with tempo 120, `bakeParamsFor` gives
  `warpSpeed = 12.0` (finite), and `bakeClip` of a 480-frame ramp keeps more than one frame; a slot
  holding 1e-307 gives a non-finite speed — the case the floor keeps out of the model.
- `:551` `aLegacyWarpBpmStaysLoadableAndEditable` — a cell set to 1e-307 directly (what an older
  project holds) survives the clip's save/restore exactly, stays editable with its own warp_bpm
  re-sent (`{"gain_db": -3, "warp_bpm": 1e-307}` is accepted, gain changes, warp_bpm is unchanged),
  still refuses a new out-of-range value in that cell and in a fresh cell, and can be corrected to
  120.0.
- Determinism: fixed literals through `ControlRegistry::invoke`; no clock, sleep, thread or
  injected time.
- Realtime: all three run in the command handler (control thread); the audio thread never calls
  `setWarpBpm`, and `bakeClip` is model-thread only by its own contract
  (`include/SessionAudioBake.h:57-59`).
- Platform: C++20 `<cmath>` + QtCore only; no Qt-6-only API, so the Qt 5 / MSVC hosted build sees
  the same code.

### Commands and EXIT codes, round 2 (all seen this session)

Log folder `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-69.r2/logs`; every build, ctest and
gate ran as a background process (shared build queue), each wrote its log and echoed `EXIT=<code>`.
ctest ran from `build/tests` with the session's `QT_QPA_PLATFORM=offscreen`.

| Step | Command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target SessionCommandArgsTest -j4` > `build-1.log` | 0 |
| RED run (product at HEAD, tests new) | `ctest -R SessionCommandArgsTest --output-on-failure` > `test-1.log` (`1e-307 was accepted`, plus the legacy case) | 8 |
| GREEN build | same build > `build-2.log` | 0 |
| GREEN run | same ctest > `test-2.log` | 0 |
| GREEN, per-case | `ctest -R SessionCommandArgsTest -V` > `test-3.log`: 11/11 `PASS`, including the three warp cases | 0 |
| Family build (header changed) | `cmake --build build --target zene SessionMalformedAttributeTest SessionAudioCellPlaybackTest SessionCellPlaybackMenuTest SessionTransitionsTest SessionModelTest ControlSessionRecordLandTest ControlSessionRecordLandUndoTest ControlSessionRecordLandPlaybackTest MidiCommandBindingsTest -j4` > `build-3.log` | 0 |
| Family run | `ctest -R 'SessionCommandArgsTest\|SessionMalformedAttributeTest\|SessionAudioCellPlaybackTest\|SessionCellPlaybackMenuTest\|SessionTransitionsTest\|SessionModelTest\|ControlSessionRecordLand\|MidiCommandBindingsTest'` > `test-4.log` (10/10) | 0 |
| 4b patch | `git diff -- src/core/ControlCommandsSession.cpp src/core/ControlCommandsSessionShared.h > logs/fix.patch` | 0 |
| 4b revert | `git apply -R logs/fix.patch` | 0 |
| 4b RED build | `cmake --build build --target SessionCommandArgsTest -j4` > `build-4.log` | 0 |
| 4b RED run | `ctest -R SessionCommandArgsTest` > `test-5.log` (`FAIL! aWarpBpmOutsideTheClipsTempoRangeIsRefused`, `FAIL! aLegacyWarpBpmStaysLoadableAndEditable`) | 8 |
| 4b reapply | `git apply logs/fix.patch` | 0 |
| 4b GREEN build | same build > `build-5.log` | 0 |
| 4b GREEN run | `ctest -R SessionCommandArgsTest` > `test-6.log` (1/1) | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` > `gates-1.log` | 0 (`RESULT: PASS`, 8/8) |

Round 1 (already on the branch, commits `dba9671611`, `1f1ea9b751`): RED `test-1.log` EXIT=8,
GREEN `test-3.log` EXIT=0, family `test-4.log` EXIT=0, 4b `test-5.log` EXIT=8 / `test-6.log`
EXIT=0, gates `gates-2.log` EXIT=0 — logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-69.r1/logs`. Round 1 also moved the helper
from `ControlCommandsSession.cpp` (498 → 511 code lines, gate 7 FAIL) into the shared header; the
files stay at 499 / 352 / 393 code lines now.

## Self-check

- Verdict REAL, with file:line evidence and the RED runs (`test-1.log`, `test-5.log`) that reproduce
  the defect through the command surface.
- The regression fails without the product change and passes with it: `test-5.log` EXIT=8,
  `test-6.log` EXIT=0, same test binary, product patch only reversed and re-applied. No skip, no
  weakened assertion.
- Cause and completeness: `applySlotShape`'s only caller is the handler, `setWarpBpm`'s only product
  caller is `applySlotShape`, the other ingress (the reader) is unchanged and bounded, and the GUI
  form supplies the cell's own values. The command's accepted set is inside what the reader keeps,
  so nothing accepted here is later replaced on load; the one tolerated value is the cell's own
  stored one, which cannot be introduced anywhere new.
- No collateral: the 10-test session family passes (`test-4.log`), including
  `SessionMalformedAttributeTest` (the reader's boundaries), `SessionAudioCellPlaybackTest` (the
  bake at 60/240 BPM) and `SessionCellPlaybackMenuTest` (the GUI form's 97.5/98.5/132.0). Old
  projects load exactly as before — the reader was not touched — and a legacy cell stays editable,
  which `aLegacyWarpBpmStaysLoadableAndEditable` asserts.
- Determinism: literal values through `ControlRegistry::invoke`; no wall-clock, sleep or race. No
  seam was needed: the command and `bakeParamsFor`/`bakeClip` are synchronous and deterministic.
- Realtime and undo: no audio-thread code touched; the check runs in the command handler before
  anything is captured, one edit is still one journal step and a refusal records none (asserted via
  `control.transactions`' own `count`).
- Registration and gates: PASS (`gates-1.log`), no new files, no schema/description change, no new
  control command; the file-length ratchet holds (499 / 352 / 393 code lines).
- The reviewer's three points: the lower boundary is defined and tested through the command and the
  playback arithmetic (§1), old projects load and stay editable (§2), and `git status` is clean with
  no untracked `Testing/` (§3).
- ALREADY-FIXED / FALSE-POSITIVE question: N/A — the verdict is FIXED (REAL), and the reviewable
  proof is the RED runs in `test-1.log` (product at HEAD, `warp_bpm 1e-307 was accepted`) and
  `test-5.log` (product patch reversed), not a citation alone.

## Other findings

- Same handler, same class of defect, different field: `gain_db` still reaches
  `ClipSlot::setGainDb` unbounded (`src/core/ControlCommandsSession.cpp:209`) while the reader
  clamps it to [-60, 24] (`sessionSerialization::gainDbAttribute`,
  `src/core/SessionModelPrivate.h:83-89`). Already an "Other finding" in
  `docs/qwen-fixes-2026-10/cluster-new-p14-299.md`; not fixed here.
- `tools/mcp-zene-control/zene_control/commands_snapshot.json` still documents `warp_bpm` as a bare
  number, so the range lives only in the handler; adding bounds there would move the snapshot
  canary and is a contract change, not part of this bug.
- A saved slot whose `warp` is off persists no `warpbpm` at all (`src/core/SessionClip.cpp:174-177`),
  so such a cell reloads at the 120 default. Pre-existing and unchanged; noted because it bounds
  what "the value survives a reload" can mean.
