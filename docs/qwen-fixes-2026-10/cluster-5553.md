FALSE-POSITIVE

# cluster 5553 - "Lane index zero cannot distinguish 'no lane' from the first lane"

Finding (Luna's patrol, `include/Clip.h:~200`): "`laneIndex` defaults to 0, and an absent saved
attribute resets it to 0, while lane indices start at 0. A track has lane 0 and a clip has no lane
assignment; the clip's value is indistinguishable from membership in lane 0." Suggested fix: an
optional value, or a sentinel outside the valid index range.

## Verdict and the contract that decides it

FALSE-POSITIVE. The value conflation is real, and it is the design: **lane 0 is the track's base
lane, and every clip starts on it**. There is no separate "no lane" state in this feature for a
clip to lose, and no behaviour that the conflation gets wrong. The code says so in the one place
that owns the tag:

- `include/Clip.h:179-195` - "The take lane this clip belongs to ... **0 by default** ... It is
  written with the clip's other non-default attributes (`Clip::saveClipEdits`) and **resets to 0
  when the attribute is absent**, so a clip with no lane writes nothing at all ... the attribute's
  name, value vocabulary and write rule **deliberately do NOT move** - byte identity for every file
  carrying it". Member: `include/Clip.h:425` (`int m_laneIndex = 0;`).
- `src/core/Clip.cpp:469-476` - the write rule: `if (m_laneIndex > 0) element.setAttribute("lane", ...)`.
- `src/core/Clip.cpp:638` - the restore schema: `{ "lane", "0" }, // absent => never assigned to a
  take lane (lane 0)`.
- `src/core/Clip.cpp:736-742` - the load rule, with its reason: "Every file written before comping
  has no `lane`, so such a clip loads as lane 0 and the pre-edit state stays reachable from a
  journal checkpoint."
- `src/core/TakeLane.cpp:288-296` (`addLane()`, first index 0) and `:316-319` (`baseLane()` = the
  lowest index the track has); `include/TakeLane.h:28-34` (I6/I7/I9), `:213-214`.
- `docs/COMPING.md:18-20` - "a take is just a clip that carries a **lane tag**, `Clip::laneIndex()`
  (**default 0**), serialised as the `lane` attribute"; `:32-34` - clips keep their tag after a lane
  is removed and an index is never recycled; `:42-44` - paste "clear the copied take-group and lane
  tags **to lane 0**"; `:55-59` - "an unselected tick inside the span is the **base lane's**, which
  is the region a comp falls back to when no take was chosen".

## The consumer surface reads lane 0 as a real lane, everywhere

No reader treats 0 as "absent"; the two readings never disagree in the tree:

| consumer | file:line | reads 0 as |
|---|---|---|
| `InstrumentTrack::compPlays` | `src/tracks/InstrumentTrack.cpp:950-958` | the base lane the composite can select |
| `InstrumentTrack::takePlays` | `src/tracks/InstrumentTrack.cpp:963-969` | (guarded by `hasTakeGroup()`) |
| `namedByComposite` / `activeTakeForPlayback` | `src/tracks/SampleTrack.cpp:119-133`, mute override at `:200` | a lane a segment may name |
| comp slip readers | `src/core/CompSlip.cpp:58,117` | a lane a segment may name |
| `resolveSource` / `takeAt` / `containsTake` | `src/core/TakeLane.cpp:539-568`, `:148-155` | the lane to resolve onto |
| `comp.get_state` lane listing | `src/core/ControlCompSupport.cpp:96-102` | a lane's takes |
| `comp.assign` `previous_lane` | `src/core/ControlCommandsComp.cpp:330-333` | the clip's current lane |
| consolidate / paste onto the base lane | `src/core/ControlCommandsConsolidate.cpp:202`, `src/core/ControlCommandsRange.cpp:332`, `src/gui/tracks/TrackContentWidget.cpp:541` | the lane an ordinary clip belongs to |
| take-lane rows | `src/gui/tracks/TakeLaneRows.cpp:96-105` | a row a clip is drawn in |
| comp gate on the render path | `src/core/SamplePlayHandle.cpp:613-638`, `:641-663` | the lane whose spans gate this clip |

## The conflation is pinned by green tests, and I ran them

- `tests/src/core/TakeLaneTest.cpp:486-512` `anUntouchedTrackAndClipWriteNothing()`: "a clip that
  is not a take writes no lane attribute"; `:492` `QCOMPARE(clips[0]->laneIndex(), 0);`, `:501` the
  element carries no `lane`, `:511` after `removeAttribute("lane")` + `loadSettings`,
  `QCOMPARE(clips[0]->laneIndex(), 0);` ("an element WITHOUT it loads as lane 0", `:504-507`).
- `tests/src/core/TakeLaneCompTest.cpp:596-602`: "Two takes: the clip nobody assigned is on the base
  lane (0) ..." and the `comp.get_state` reply lists that clip as lane 0's take; `:573`
  `previous_lane` is 0 for a clip that was never assigned.
- `tests/src/tracks/TakeLaneCompPlaybackTest.cpp:700-728` `midiNotesPlayWhereTheirLaneIsSelected()`:
  a clip left at the default tag is comped as lane 0 (`:719-722`); `:291-301`
  `aMutedTakeSoundsOnlyWhereTheCompositeSelectsItsLane()`: "A gapless comp: the base lane
  everywhere" (`selectSegment(0, length, 0)`).
- `tests/src/core/RecordingRealtimeTest.cpp:1398-1400` records the consequence in its own words:
  "a clip with no take group has the default `laneIndex` 0, so lane 0 counts it."

Run this session (both binaries built first, `build-1.log`):

```
cd build/tests && ctest -R '^(TakeLaneTest|TakeLaneCompPlaybackTest)$' --output-on-failure
1/2 Test #274: TakeLaneTest .....................   Passed    0.77 sec
2/2 Test #698: TakeLaneCompPlaybackTest .........   Passed    0.67 sec
100% tests passed out of 2        EXIT=0          (test-1.log)
```

## Why the suggested fix is a format change, not a bug fix

A sentinel (`-1`) or an optional cannot be added without breaking one of the three rules a fix here
must keep. I worked each through against the writer, the schema and the loader:

1. **Writing the sentinel adds bytes to clips that write none today.** `saveClipEdits` writes
   `lane` only when `> 0` (`src/core/Clip.cpp:469-476`); emitting `lane="-1"` for every unassigned
   clip would put an attribute on every clip in every project and break the additive rule
   (`include/TakeLane.h:32-34`, `include/Clip.h:185-187`, and the assertion at
   `tests/src/core/LanesUpconvertTest.cpp:214-215` "a clip on lane 0 must write no lane
   attribute").
2. **Making absent load as the sentinel drops existing lane-0 takes.** Today's builds write nothing
   for a lane-0 clip, so `absent -> -1` would turn every existing lane-0 take into "no lane": it
   would stop being found by `takeAt()` (`src/core/TakeLane.cpp:553`), be reported `unresolved`
   (`src/core/ControlCompSupport.cpp:186-201`), and be silenced wherever the composite selects lane
   0 (`src/core/SamplePlayHandle.cpp:641-663` gates every frame by gain 0 outside the lane's spans).
   That contradicts `src/core/Clip.cpp:736-741` and "old projects load exactly as before".
3. **Keeping absent -> 0 makes the sentinel non-persistent, and it changes journal restores either
   way.** A checkpoint restores by re-loading the clip element (`src/core/Clip.cpp:736-742`), so a
   `-1` in memory returns as 0 after any save, load or undo - the distinction would not survive the
   session it was introduced in. With `absent -> -1` instead, the undo of `comp.assign lane 1` on a
   lane-0 clip would restore "no lane" and lose the membership it had.

So a real distinction needs a new on-disk marker plus a migration, the comp command schemas
(`comp.assign`'s `lane` / `previous_lane` are `integerProperty(0, MaxSongLength)`,
`src/core/ControlCommandsComp.cpp:295-303`) and a rewrite of the four tests above - an owner
decision, not a bug fix. This unit reports the decision instead of guessing it (the finding is filed
as `needs_context`).

## Test matrix (procedure step 3)

| path | applies to this verdict |
|---|---|
| normal | covered by the two tests above, which drive create / tag / select / save / load |
| failure (invalid lane) | not part of the claim; `comp.assign` already refuses a lane the track lacks (`src/core/ControlCommandsComp.cpp:318-323`) |
| exhaustion | not part of the claim; lane-number exhaustion is covered by `RecordToolsTest.cpp:163-166` and its two slots |
| reconfiguration (lane removal) | not part of the claim; `removeLane` re-points segments and clips keep their tag by design (`docs/COMPING.md:32-34`) |
| audio thread | no product change; the render path's gate is read-only (`src/core/SamplePlayHandle.cpp:613-663`) |
| supported platforms | no product change, so no new build requirement; the run above is this box's Qt 6 Linux build |

## Commands run and their EXIT codes

| # | command | log | EXIT |
|---|---|---|---|
| 1 | `cmake --build build --target TakeLaneTest TakeLaneCompPlaybackTest -j4` | `build-1.log` | 0 |
| 2 | `cd build/tests && ctest -R '^(TakeLaneTest\|TakeLaneCompPlaybackTest)$' --output-on-failure` | `test-1.log` | 0 |
| 3 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | 0 |
| 4 | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> 5553` | `submit-1.log` | 0 |

Gate table (`gates-1.log`, base `8e48d6bd3`): fork-sources, all-sources-reproduce,
no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length - all
PASS, `RESULT: PASS`, `EXIT=0`.

The pre-submit check (`submit-1.log`) reports `PASS  commits on the branch`, `PASS  working tree
clean`, `PASS  report docs/qwen-fixes-2026-10/cluster-5553.md`, `PASS  tests added or changed -
claim-only closure: independent QA must verify its cited code/contract`, `PASS  gates
(feature_check.py)`, then `RESULT: PASS - submit`, `EXIT=0`; its five ASK items are answered in the
section below.

No RED/GREEN run: the verdict is FALSE-POSITIVE, no product code changed, so there is no fix to
revert. The evidence is the code references above plus the run of the tests that pin the behaviour.

## Self-check

- **ASK "the regression test FAILS with your product change reverted and PASSES with it"**: not
  applicable - no product change (FALSE-POSITIVE). The two runs above are the existing tests that
  pin the contested behaviour, and both pass (`test-1.log`, EXIT=0). Nothing in the tree is modified
  by this report.
- **ASK "the test is deterministic"**: the evidence run is the project's own suite, run from
  `build/tests`; no timing, sleep, seam or injected value was needed or added.
- **ASK "the fix is at the cause and complete: every caller and sibling checked"**: there is no fix;
  the caller walk is the consumer table above, every `Clip::laneIndex()` reader in `src/` and
  `include/` (16 sites, including the render path, the command replies, persistence and the two GUI
  row painters). All read lane 0 as a lane; none reads it as absence.
- **ASK "no collateral damage"**: nothing changed, so no saved data, limit or caller is affected.
  The report explains why every candidate sentinel *would* damage one of those.
- **ASK "if ALREADY-FIXED or FALSE-POSITIVE: the code or the intended contract"**:
  `include/Clip.h:179-195` and `:425`, `src/core/Clip.cpp:469-476`, `:638`, `:736-742`,
  `docs/COMPING.md:18-20`, `:42-44`, `:55-59`, plus the green tests
  `tests/src/core/TakeLaneTest.cpp:485-512` and `tests/src/core/TakeLaneCompTest.cpp:596-602`.

## Other findings

Not fixed here (out of this unit's scope):

1. **"Lane 0 is a *real* lane and can be removed", leaving untagged clips on a retired tag.**
   `removeLane` never re-tags clips (`src/core/TakeLane.cpp:329-344`) and `addLane` never reuses an
   index, which is documented (`docs/COMPING.md:32-34`), so after `comp.lane_remove 0` an ordinary
   clip carries a tag naming a lane the track no longer has, and `src/core/SamplePlayHandle.cpp`
   gates it to silence. Any owner-side redesign for the finding above should decide this case too.
2. **`comp.assign` cannot report "no previous lane".** Its `previous_lane` is 0 for a clip that was
   never assigned (`src/core/ControlCommandsComp.cpp:330-339`, pinned by
   `tests/src/core/TakeLaneCompTest.cpp:573`), while a record report answers `-1` for a clip with no
   take group (`src/core/MidiTakeRecorder.cpp:71`). Two replies, one state, two encodings.
3. **Comment/doc wording.** `src/core/ControlCommandsComp.cpp:359-362` says paste puts a clip on
   "the base lane", while the code passes a literal `0` and `docs/COMPING.md:42-44` says "to lane
   0"; those differ once lane 0 has been removed. Wording only - the behaviour is documented and
   pinned by `tests/src/gui/TrackViewDeferredLifetimeTest.cpp:188`.
4. **Adjacent lead, not verified by a test.** An audit pass reported that `takeAt()`
   (`src/core/TakeLane.cpp:553-568`) returns the first clip in track order carrying a lane index, so
   two clips sharing index 0 (a Keep-History shell and its lane-0 copy) can make `comp.get_state`'s
   `resolved[].clip` name the silent one. I did not reproduce it; it belongs in its own unit.

## Prevention / recurrence

The pattern behind this finding is a **default value that is also a valid value**, which a static
matcher cannot separate from a real `-1`-style sentinel. What would have caught it as *intended*
rather than as a defect is the contract being stated where the tag is read, not only in the model
docs: `include/Clip.h:179-195` and `docs/COMPING.md:18-20` already say it; `include/Clip.h` does not
say that lane 0 is the base lane that every clip starts on and that no reader may treat 0 as
absence. A one-line addition there is the narrow follow-up I would propose for the owner's wording
pass. No new gate is proposed: a rule that flags "default equal to a valid index" would fire on
every `dsp`/`Color`/`index` default in the tree and block legitimate code.
