FIXED

# Cluster new-p15-268-port — the documented no-track value is a valid track ID

Port of the accepted `new-p15-268` fix (`0f347e431b`: "name and document
AutomationTrack's no-track sentinel (-1)", base `8e48d6bd3`) to this line
(`b0a1ed68be`, train-76). The defect was still present here unchanged, so the
finding is REAL on this branch and the port re-applies the fix by hand (no
merge, no cherry-pick). One adaptation was needed: this line also carries
`new-p15-267`'s non-negative guard in the loader, which the original base did
not have; the port keeps that guard and only names its fallback.

## Verdict

REAL, now fixed. The defect is in the PUBLIC CONTRACT
(`include/AutomationTrack.h`), not in the stored value: every writer and
reader of the `follows` relation already uses `-1` for "no track" and treats
`0` as a real track id, while the public comment above `followsTrack()` told
callers that `0` means "none". A caller who followed that comment and called
`setFollowsTrack(0)` to clear the association made the lane follow track 0 —
the harm the finding describes.

## Evidence before the fix (file:line on this branch, pre-fix)

- `include/AutomationTrack.h:58` (pre-fix): "the track this automation lane
  belongs to (its Track::id(), 0 for none)" — the false half of the contract.
- `include/AutomationTrack.h:66` (pre-fix): `int m_followsTrack = -1;  // no
  track: ids start at 0, so 0 is a track` — the member said the opposite of
  the public comment.
- `src/tracks/AutomationTrack.cpp:71` (pre-fix): `if (m_followsTrack >= 0)
  { setAttribute("follows", ...) }` — a lane set to `0` is SAVED as following
  track 0; a lane at `-1` saves nothing.
- `src/tracks/AutomationTrack.cpp:87` (pre-fix, after new-p15-267):
  `m_followsTrack = (followsOk && followsId >= 0) ? followsId : -1;` — a
  missing, unparseable or negative `follows` becomes `-1`, not `0`.
- `src/core/ControlCommandsAutomation.cpp:97` (pre-fix):
  `followedId = lane != nullptr ? lane->followsTrack() : -1`, reported only
  when `>= 0` (`:98-99`) — the agent surface also said `-1` is "none", `0` is
  a track.

The RED run reproduced it (see Commands): `NamesNoTrackId<Lane>` returned
FALSE and the comment still says "0 for none", quoted verbatim in
`logs/test-1-red.log`.

## The fix (smallest change at the cause, ported)

- `include/AutomationTrack.h:41-47` — `static constexpr int NoTrackId = -1;`
  with the contract spelled out: ids start at 0, so 0 is a REAL track and
  `-1` is the one no-track value every reader/writer uses.
- `include/AutomationTrack.h:66-69` — the public `followsTrack()` comment now
  documents `NoTrackId (-1)` and says 0 is a real track; "0 for none" is gone.
- `include/AutomationTrack.h:75` — the member default is `NoTrackId`.
- `src/tracks/AutomationTrack.cpp:71-72` — the save comment states that a
  real id, 0 included, is written and `NoTrackId` writes nothing (the
  condition itself stays `>= 0`, so a malformed negative id is still dropped
  exactly as before).
- `src/tracks/AutomationTrack.cpp:88` — the load fallback stores `NoTrackId`;
  the new-p15-267 guard `(followsOk && followsId >= 0)` is kept verbatim, so
  the stored value is unchanged (-1).
- `src/core/ControlCommandsAutomation.cpp:97` — `automation.get_state`'s
  "not an automation lane" case uses `AutomationTrack::NoTrackId`.

No behaviour changes: the same `-1`/`0` values are stored, saved, loaded and
reported as before. Only the public contract and the name for it changed, and
no command was added or removed (the ControlCommandsSnapshot canary is
untouched; no `ControlCommands*` command definition changed).

## Test matrix

| Path | How it is covered | Result |
|------|-------------------|--------|
| normal: a lane belongs to no track | `AutomationTrackTest::testFollowsTrackDocumentsTheNoTrackSentinel` sets `NoTrackId` and saves: no `follows` attribute is written (same as before the fix) | passes with the fix |
| normal: 0 is a real track | same test saves a lane set to `0`: `follows="0"` is written — the value the old comment called "none" | passes with the fix |
| the reported defect (public contract) | same test requires `AutomationTrack::NoTrackId == -1` and reads `include/AutomationTrack.h`: the comment above `followsTrack()` must name `NoTrackId`/`-1` and must not say "0 for none" | FAILS without the fix (EXIT=8), passes with it (EXIT=0) |
| failure: malformed `follows` | `AutomationTrackTest::testMalformedFollowsIdIsNoTrack` (existing, unchanged) — `follows="bad"` and an absent attribute still load as `-1`, `follows="3"` still loads as 3 | passes |
| failure: negative/overflow `follows` | `AutomationTrackTest::testNegativeFollowsIdIsNoTrack` (existing, new-p15-267) — `-2`, INT_MIN and `2147483648` load as `-1`, `0` loads as 0, save/reload agrees | passes |
| exhaustion | no resource, buffer or count is involved; no limit or check was added | not applicable |
| reconfiguration: save/load round trip | `AutomationLaneChildrenTest::followAndFoldSurviveSaveAndLoad` plus the family run below (3/3) | passes |
| audio thread | one `static constexpr` and comments; `followsTrack()`/`setFollowsTrack()` are pre-existing inline `int` accessors, and no caller of them is in `play()`/process code. Nothing allocates, locks, waits or logs | no new audio-path work |
| platforms | a C++20 `static constexpr` data member and a `concept` in the test (the test file already uses concepts) — no Qt API, no Qt-6-only call, no platform branch | builds here (GCC, Qt 6); same declaration compiles on the Qt 5/MSVC path as in the original fix |

Deterministic: the test builds a `QDomDocument` in memory and reads
`include/AutomationTrack.h` as data (the same seam the original fix used).
No wall clock, sleeps, threads, files written or ordering dependency.

## Commands run and EXIT codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-268-port.r2/logs/`.

| # | Command | Log | EXIT |
|---|---------|-----|------|
| 1 | `cmake --build build --target AutomationTrackTest -j4` (RED, test only) | `build-1-red.log` | 0 (the test compiles pre-fix: the new checks live in a template, so the missing name is not a build error) |
| 2 | `ctest -R '^AutomationTrackTest$' --output-on-failure` from `build/tests` (RED) | `test-1-red.log` | 8 — `FAIL! … testFollowsTrackDocumentsTheNoTrackSentinel`, `NamesNoTrackId<Lane>` returned FALSE; the comment still says "0 for none" |
| 3 | `cmake --build build --target zene AutomationTrackTest AutomationLaneChildrenTest AutomationLanesTest -j4` (GREEN) | `build-2-green.log` | 0 |
| 4 | `ctest -R '^(AutomationTrackTest\|AutomationLaneChildrenTest\|AutomationLanesTest)$' --output-on-failure` from `build/tests` | `test-2-green.log` | 0 — 3/3 passed |
| 5 | `git diff -- include/AutomationTrack.h src/tracks/AutomationTrack.cpp src/core/ControlCommandsAutomation.cpp > logs/fix.patch` | `fix.patch` | DIFF_EXIT=0 |
| 6 | `git apply -R logs/fix.patch` | (session output) | APPLY_REVERSE_EXIT=0 — `git status` then showed only the test file and `tests/upstream-modifications.txt` |
| 7 | `cmake --build build --target AutomationTrackTest -j4` (reverted) | `build-3-reverted.log` | 0 |
| 8 | `ctest -R '^AutomationTrackTest$' --output-on-failure` (reverted) | `test-3-reverted.log` | 8 — same FAIL as run 2 |
| 9 | `git apply logs/fix.patch` | (session output) | APPLY_EXIT=0 |
| 10 | `cmake --build build --target AutomationTrackTest -j4` (restored) | `build-4-restored.log` | 0 |
| 11 | `ctest -R '^AutomationTrackTest$' --output-on-failure` (restored) | `test-4-restored.log` | 0 |
| 12 | `cmake --build build --target zene -j4` | `build-5-zene.log` | 0 |
| 13 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-1.log 2>&1` | `gate-1.log` | 0 — fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures PASS; complexity and file-length "no new item in your files" PASS; `RESULT: PASS` |

## Registration

No new source file. `tests/upstream-modifications.txt` gained one line per
changed inherited file (`include/AutomationTrack.h`,
`src/tracks/AutomationTrack.cpp`, `src/core/ControlCommandsAutomation.cpp`,
`tests/src/tracks/AutomationTrackTest.cpp`) naming cluster
`new-p15-268-port`; each file already had an entry, and the list still ends
with a newline. `tests/CMakeLists.txt` already registers
`AutomationTrackTest`, so the test needs no registration change. The
fork-sources / all-sources-reproduce / no-upstream-regression gates pass
(run 13).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES
  with it (exit codes):** proven both ways this session. RED before the fix:
  `ctest` EXIT=8 (`test-1-red.log`). Product-only patch reversed
  (`git apply -R logs/fix.patch`, APPLY_REVERSE_EXIT=0), rebuilt (EXIT=0),
  `ctest` EXIT=8 (`test-3-reverted.log`, same FAIL). Patch re-applied
  (APPLY_EXIT=0), rebuilt (EXIT=0), `ctest` EXIT=0
  (`test-4-restored.log`). The test file was never inside the patch
  (runs 5–6: `git diff --` listed only the three product files).
- **The test is deterministic:** it reads `include/AutomationTrack.h` as a
  file and compares the constant's value and the saved attribute string via
  an in-memory `QDomDocument`. No wall clock, sleeps, threads, timers or
  ordering dependency.
- **The fix is at the cause and complete; every caller and sibling
  checked:** the false public comment and the missing name are the cause.
  `setFollowsTrack` has one product caller
  (`src/core/ControlCommandsAutomationLanes.cpp`, passing `owner->id()`, a
  real id); the readers (`Track::automationLaneChildren`,
  `ArrangementEdits`, `TrackContainerView`, `TrackView`,
  `ControlCommandsAutomation.cpp:97-99`) all test `>= 0` / `< 0`, i.e. "a
  real, non-negative id", and are deliberately left as they were — rewriting
  them as `!= NoTrackId` would turn a malformed negative id from a
  hand-edited file into an owner, a behaviour change outside this bug. The
  loader's new-p15-267 guard is kept verbatim. No header-only change was
  missed: `zene` and all three family test targets were rebuilt (run 3).
- **No collateral damage:** the stored, saved, loaded and reported values
  are identical (-1 for none, 0 for track 0); no limit, rejection or new
  check was added. `testMalformedFollowsIdIsNoTrack` and
  `testNegativeFollowsIdIsNoTrack` (unchanged) still pass, and the
  round-trip family (`AutomationLaneChildrenTest`, `AutomationLanesTest`)
  passes 3/3 (run 4). Old projects load exactly as before.
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed — verdict FIXED, defect
  shown at pre-fix `include/AutomationTrack.h:58` and reproduced by run 2.
- **Undo / realtime / control commands:** none touched. No command added,
  no undo step introduced, and no code that runs on the audio thread
  changed (a `static constexpr` and comments; the loader/saver are
  document-load only), so the ControlCommandsSnapshot canary is unaffected.
- **Sibling commands in the changed command file** (`src/core/
  ControlCommandsAutomation.cpp`): `automation.add_point`, `automation.
  add_trim`, `automation.clear`, `automation.draw_shape`,
  `automation.editor_mode`, `automation.last_touched`,
  `automation.latency_compensation`, `automation.mode_set`,
  `automation.move_point`, `automation.ramp_get`, `automation.ramp_set`
  and `automation.record_mode_set` operate on points, modes and parameters
  of a resolved track/clip and neither read nor write `followsTrack()` — a
  grep of `src/` for `followsTrack` finds only
  `ControlCommandsAutomation.cpp:97` (this fix) and `AutomationTrack`
  itself. `automation.get_state` is the one reader (reported value
  unchanged: `NoTrackId` still reports no owner, any `>= 0` id still
  resolves). `automation.lane_add` is the one writer, via
  `ControlCommandsAutomationLanes.cpp:76` (`lane->setFollowsTrack
  (owner->id())`, always a real non-negative id, never the sentinel).
  `automation.lanes_set_collapsed` goes through
  `Track::automationLaneChildren()`, which compares `followsTrack()` for
  equality with the owner's id and is unaffected. No command was added,
  removed or renamed, so `commands_snapshot.json` is untouched.
- **Combined gate table:** run 13, EXIT=0, all eight rows PASS for this
  patch (`gate-1.log`).

## Other findings

- None encountered in this area. (The change does not touch `src/gui`, undo,
  or the audio thread, so no GUI harness run or state sequence was required.)
