FALSE-POSITIVE

# Cluster new-p14-395: range edits may bypass clip locks

Finding: `src/core/ArrangementEdits.cpp` (`deleteRange`, now `:176`; `cropToRange`, now `:186`) split and delete
clips without asking `EditLocks`, so a range command wired to those helpers "can alter or remove a locked clip".
The trigger it gives: lock a clip, then run a range deletion or crop that intersects it.

Half of it is true: the two helpers are lock-agnostic primitives (`include/ArrangementEdits.h:75-80`) and neither
looks at `EditLocks`. The defect it draws from that is not real: every product caller refuses the whole range edit
*before* a helper runs, so no range deletion, crop, split or insert-time can split, delete or shift a locked clip.
The trim/crossfade path the finding compares against (`lockedUnder` / `applyOverlap`, `ArrangementEdits.cpp:462-488`)
is not the only guard; the range family's guard sits one layer up, in the command handlers, and it is stricter (it
refuses the whole track, not just the locked clip).

No product change is made, so there is no defect to regress and no test to add (a test that passes on unchanged
code would prove nothing). The evidence is code plus a run: the exact trigger was driven and was refused.

## Evidence (branch `bugs/qwen-new-p14-395`, base `8e48d6bd35`)

1. **The helpers have exactly two product call sites, and both sit behind the lock preflight.**
   `src/core/ControlCommandsRange.cpp:260` (`range.delete` → `arrangement::deleteRange`) and `:271`
   (`range.crop` → `arrangement::cropToRange`). A `multi_grep` over every `*.cpp` / `*.h` of the worktree for
   `deleteRange` and `cropToRange` returns those two files only: the definitions
   (`src/core/ArrangementEdits.cpp:176`, `:186`), the declarations (`include/ArrangementEdits.h:77`, `:80`), and
   those two call sites. No GUI file, script, plug-in or test calls either helper directly.
2. **`beginEdit` refuses the edit when a lock covers any clip on a covered track.**
   `src/core/ControlCommandsRange.cpp:105-127`: it resolves `range.tracks()`, then
   `if (const Track* locked = lockedTrack(*tracks))` (`:114`) fails the call with `ControlErrorKind::Refused`
   before `control::addUndoStep` (`:123-125`) and before any handler body runs. `lockedTrack`
   (`src/core/ControlCommandsRange.cpp:83-91`) returns the first covered track that is locked itself **or** that
   carries a locked clip (`locks.locks(c)` is "the clip is locked, or its track is", `src/core/EditLocks.cpp:180-184`).
   `range.delete`, `range.crop`, `range.split`, `range.insert_time`, `range.fade`, `range.paste` and
   `range.duplicate` all begin with it (`:257`, `:268`, `:156`, `:286`, `:209`, `:344`, `:355`).
3. **`range.delete`'s ripple path has its own second preflight for tracks it does not cover.**
   With ripple on, the gap is closed on tracks outside the range too, so
   `src/core/ControlCommandsRange.cpp:251-256` asks `lockedTrack(others)` (`:254`) *before* `beginEdit` checkpoints
   anything and before `rippleOthers` shifts a clip. `arrangement::deleteRange(..., ripple=true)` itself only shifts
   the track it was given (`src/core/ArrangementEdits.cpp:182`), which `beginEdit` already cleared.
4. **The run: the trigger is refused and the clips do not move.**
   A temporary probe case in `tests/src/core/RangeEditsTest.cpp` (reverted before commit; the product and the test
   files are unmodified) locked the clip the range covers, then called the commands through
   `ControlRegistry::instance()->invoke`, i.e. exactly what a socket client or a menu item does. Output, from
   `new-p14-395.r2/logs/probe-test-1.log` (round 2, lines 38-42; round 1's `probe-test-2.log` has the same five
   lines):

   ```
   PROBE range.delete ok= false kind= 5 msg= "trk-77 (or a clip on it) is locked against editing
         (track.set_locked / clip.set_locked unlocks it)" spans= QList(std::pair(0, 576))
   PROBE range.crop   ok= false kind= 5 msg= "trk-77 (or a clip on it) is locked against editing ..."
         spans= QList(std::pair(0, 576))
   PROBE range.split  ok= false kind= 5 msg= "trk-77 (or a clip on it) is locked against editing ..."
         spans= QList(std::pair(0, 576))
   PROBE unlocked range.delete ok= true spans= QList(std::pair(0, 192), std::pair(384, 576))
   PROBE ripple-all range.delete ok= false kind= 5 msg= "trk-81 (or a clip on it) is locked against editing ..."
         lockedClipSpans= QList(std::pair(576, 768))
   ```

   `kind = 5` is `ControlErrorKind::Refused`. Lines 1-3 are the finding's own trigger: the clip stays one 3-bar clip
   `(0, 576)` — not split, not deleted. Line 4 is the control: with the lock cleared the same command does delete
   `[192, 384)`, so the refusal is the lock and not a broken fixture. Line 5 is the ripple-'all' variant of the
   finding (a locked clip on a track the range does *not* cover, which the gap-closing shift would have moved): it is
   refused too and the locked clip is still at `(576, 768)`.
5. **The finding reproduces a reader's view of one file, not of the code.**
   `git log -S'lockedTrack' -- src/core/ControlCommandsRange.cpp` returns a single commit, `cc54951256`
   ("0.5.0 bug hunt: 166 defects confirmed and fixed…", 2026-10-03), whose diff adds `lockedTrack`, the
   `beginEdit` preflight and the `deleteRange` `others` guard together. `git show cc54951256^:src/core/ControlCommandsRange.cpp`
   has no `lockedTrack`, so the guard was absent before that date. The finding's line 154 dates from *after* it:
   `deleteRange` sits at line 152 in `a91d7317ce` (2026-10-16) and at 176 at the tip. The revision the patrol read
   therefore already refused the edit; its `confidence: low` matches a file-local reading of `ArrangementEdits.cpp`
   (`deleteRange`/`cropToRange` next to `lockedUnder`, which is the lock-aware path *in that file*).

## Decision

FALSE-POSITIVE. The helpers are primitives by contract (`include/ArrangementEdits.h:75-80` documents the delete and
the crop as geometry, not as policy), and the policy is enforced at the only layer that can refuse atomically with a
typed error: the command handler, before its checkpoint. Nothing in the product reaches the helpers without it.

Why no guard is added inside `deleteRange`/`cropToRange`:

- It would be unreachable. Both call sites are already gated, so the new branch could never fire through any client
  (socket, Lua, menu, key). The definition of done asks for a regression test that fails without the fix; a guard
  behind an existing guard cannot have one.
- It would change behaviour outside the bug. The helpers return a count (`deleteRange`) or a count (`cropToRange`)
  and have no error channel; refusing at that level means a new sentinel or a changed count contract for every
  caller, including the two that must keep working.
- The finding's own fix, "preflight all affected clips for locks before mutating any track, then refuse the edit
  atomically", is what `beginEdit` already does: one preflight, over every covered track, before the checkpoint,
  with `ControlErrorKind::Refused` and a message naming the track.

## Round 2: what the pre-submit check sent back, and what changed

The send-back named one point: "proof fits the claim: no artifact shows `code-reference-or-test` (kind
code-reference (path and line that show the behaviour) or a regression-test)". The round-1 manifest
(`new-p14-395.r1/logs/proof.json`) gave each code-reference a repository `path`, a `line` and the file's `sha256`,
but no `file`; the check's own wording for that requirement is "a repository file and line". This round's
manifest,
`new-p14-395.r2/logs/proof.json`, gives every `code-reference` its repository `file` **and** `line` (`path` and
`sha256` kept). It lives in this round's run folder: the round-1 folder is mounted read-only this round
(`write_text` on `new-p14-395.r1/logs/proof.json` -> `OSError: [Errno 30] Read-only file system`), so a
manifest there cannot be refreshed and this one is the record for the current run.

Nothing about the verdict changed, and the claim was re-proved in this round rather than carried over: the same
probe was rebuilt and run from `build/tests` (`new-p14-395.r2/logs/probe-build-1.log`, `BUILD_EXIT=0`;
`probe-test-1.log`, `TEST_EXIT=0`, `Totals: 17 passed, 0 failed, 0 skipped`) and printed the same five lines as
round 1. The log lines, verbatim:

```
PROBE range.delete ok= false kind= 5 spans= QList(std::pair(0, 576))
PROBE range.crop ok= false kind= 5 spans= QList(std::pair(0, 576))
PROBE range.split ok= false kind= 5 spans= QList(std::pair(0, 576))
PROBE unlocked range.delete ok= true spans= QList(std::pair(0, 192), std::pair(384, 576))
PROBE ripple-all range.delete ok= false kind= 5 lockedClipSpans= QList(std::pair(576, 768))
```

The probe was removed again before the commit (`git checkout -- tests/src/core/RangeEditsTest.cpp`, exit 0,
`git status` clean). No product or test file changed in either round, so there is no fix to prove: a
`regression-test` artifact needs a non-zero `red_exit`, and nothing on this branch can produce one. A unit test
that pins the current refusal would pass on the unchanged code — the test the procedure calls a wrong test — so
none is added.

## Checks the definition of done asks for

- **Callers and siblings (DoD 3).** `arrangement::deleteRange` / `cropToRange`: two callers, both gated
  (`ControlCommandsRange.cpp:260`, `:271`). The whole `range.*` family: `split` `:156`, `delete` `:254`+`:260`,
  `fade` `:209`, `crop` `:268`+`:271`, `insert_time` `:286`, `paste` `:344`, `duplicate` `:355` all start with
  `beginEdit`; `consolidate` is non-mutating and invokes `clip.consolidate`, which the registry lock-checks
  (`ControlRegistry.cpp:367-370`, `:483`). The GUI entry points run those commands rather than the helpers:
  `src/gui/MenuBarExtras.cpp:134` ("Delete") and `:136` ("Delete and Close Gap") both `onRange(..., "range.delete")`,
  and `src/gui/tracks/FolderSummaryLane.cpp:207` runs `range.delete`.
- **Collateral damage (DoD 4).** No product file is touched, so old projects, saves and every other caller behave
  exactly as before. `git status` is clean apart from this report.
- **Realtime, undo, commands (DoD 5).** No product change: nothing new on the audio thread, no new control command
  (the `ControlCommandsSnapshot` canary is unchanged), undo untouched.
- **Registration and gates (DoD 5 / step 5).** No new product file, so `tests/fork-sources.txt` and
  `tests/upstream-modifications.txt` are unchanged; `feature_check.py` reports `RESULT: PASS`, exit 0.

## Commands run and exit codes

Round 1 logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-395.r1/logs`, round 2 logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-395.r2/logs`; the table names the file only.

| # | Command (worktree root unless noted) | EXIT | Log |
|---|---|---|---|
| 1 | `CCACHE_TEMPDIR=$TMPDIR/ccache-probe cmake --build build --target RangeEditsTest -j4 > .../probe-build-1.log 2>&1` | 0 | `probe-build-1.log` |
| 2 | `cd build/tests && ctest -V -R '^RangeEditsTest$' --output-on-failure > .../probe-test-1.log 2>&1` | 0 | `probe-test-1.log` — 17 passed; the 4 probe lines |
| 3 | `CCACHE_TEMPDIR=$TMPDIR/ccache-probe cmake --build build --target RangeEditsTest -j4` then the same `ctest` (probe extended with the ripple-'all' case) | `BUILD_EXIT=0`, `TEST_EXIT=0` | `probe-build-2.log`, `probe-test-2.log` — the 5 probe lines quoted above |
| 4 | `git checkout -- tests/src/core/RangeEditsTest.cpp` (removes the temporary probe) | 0 | — |
| 5 | `git log --oneline -S'lockedTrack' -- src/core/ControlCommandsRange.cpp` | `EXIT_LOG_S=0` | `history-1.log` — `cc54951256` |
| 6 | `git show "a91d7317ce:src/core/ArrangementEdits.cpp" \| sed -n '/^int deleteRange(Track\*/='` (and the same line-number probe over the tip) | `EXIT_HISTORY=0` | `history-1.log` — `152`, tip `176` |
| 7 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../gate-feature-1.log 2>&1` | `GATE_EXIT=0` | `gate-feature-1.log` — `RESULT: PASS`, 0 changed files (no product change) |
| 8 | `git diff --stat 8e48d6bd35..HEAD -- src include tests` | 0, empty output | — (no product or test change on the branch) |
| 9 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../gate-feature-2.log 2>&1` (after this report was committed) | `GATE_EXIT=0` | `gate-feature-2.log` — `RESULT: PASS`, 1 changed file (this report) |
| 10 | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-395 > .../submit-check-1.log 2>&1` | `SUBMIT_EXIT=0` | `submit-check-1.log` — `RESULT: PASS - submit`, 5 ASK items answered in Self-check |
| 11 | round 2: `CCACHE_TEMPDIR=$TMPDIR/ccache-probe cmake --build build --target RangeEditsTest -j4 > .../probe-build-1.log 2>&1` | `BUILD_EXIT=0` | r2 `probe-build-1.log` |
| 12 | round 2: `cd build/tests && ctest -V -R '^RangeEditsTest$' --output-on-failure > .../probe-test-1.log 2>&1` | `TEST_EXIT=0` | r2 `probe-test-1.log` — 17 passed, the 5 probe lines at 38-42 |
| 13 | round 2: `git checkout -- tests/src/core/RangeEditsTest.cpp` (removes the probe) | 0 | — |
| 14 | round 2: `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../gate-feature-1.log 2>&1` | `GATE_EXIT=0` | r2 `gate-feature-1.log` — `RESULT: PASS`, 1 changed file |
| 15 | round 2: `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-395 > .../submit-check-1.log 2>&1` | `SUBMIT_EXIT=0` | r2 `submit-check-1.log` — `RESULT: PASS - submit` |
| 16 | round 2, after the report commits: `submit_check.py <worktree> new-p14-395 > .../submit-check-2.log` and `feature_check.py <worktree> > .../gate-feature-2.log` | `SUBMIT_EXIT=0`, `GATE_EXIT=0` | r2 `submit-check-2.log` — `RESULT: PASS - submit`; r2 `gate-feature-2.log` — `RESULT: PASS` |

The gate table (log row 7, copied from `gate-feature-1.log`):

```
feature-check kads-new-p14-395 (base 8e48d6bd3, 0 changed files; logs in .../build/feature-check)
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

It runs on 0 changed product files, which is what this verdict means: nothing changed. `submit_check.py` and the
final gate run after this report was written are recorded in the Self-check section below.

## Files committed

- `docs/qwen-fixes-2026-10/cluster-new-p14-395.md` (this report). No product, test or list file changes.

## Self-check

`python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-395` ->
`RESULT: PASS - submit`, `SUBMIT_EXIT=0` (round 1: `new-p14-395.r1/logs/submit-check-1.log`, `submit-check-2.log`
and `submit-check-3.log`; round 2: `new-p14-395.r2/logs/submit-check-1.log`, and the same check after this
round's commit as `submit-check-2.log`; every run exit 0): commits on the branch, working tree clean, this
report present, tests "claim-only closure", gates PASS. The five ASK items it leaves for the report, answered:

- **? The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Not applicable:
  there is no product change to revert. `git diff 8e48d6bd35..HEAD -- src include tests` is empty; the branch's only
  commit (`10a7af432f`) adds this report. A test added now would pass on the unchanged code, i.e. the "wrong test"
  the procedure forbids; what the procedure wants a test for — a defect — does not exist here. What was run instead
  is the finding's own trigger, driven through `ControlRegistry::instance()->invoke`, which is the socket/menu path
  (`probe-test-1.log`, `probe-test-2.log`, quoted in Evidence 4): refused, clips unchanged.
- **? The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
  No test is added, so nothing to make deterministic. The probe took no timing dependency: it created one track with
  one 3-bar MIDI clip through `Track::create` / `createClip`, set the range through `range.set`, locked the clip
  through `EditLocks::instance().setClipLocked` (the state, not a clock), invoked the commands synchronously on the
  test thread and compared tick spans. Both probe runs return the same three refusal lines byte for byte
  (`probe-test-1.log` lines 38-40 vs `probe-test-2.log` lines 38-40), with `Totals: 17 passed, 0 skipped` each time.
- **? The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
  consistent.** No change. The caller and sibling census that the verdict rests on is under "Checks the definition
  of done asks for": two helper call sites (`ControlCommandsRange.cpp:260`, `:271`), the seven range handlers that
  open with `beginEdit` (`:156`, `:209`, `:257`, `:268`, `:286`, `:344`, `:355`), the ripple-'others' guard
  (`:254`), `consolidate`'s nested `clip.consolidate` (registry-checked at `ControlRegistry.cpp:483`), and the GUI
  entry points that run the commands (`src/gui/MenuBarExtras.cpp:134`, `:136`,
  `src/gui/tracks/FolderSummaryLane.cpp:207`).
- **? No collateral damage: old projects and saved data still load as before, and any limit or check you added does
  not hit other callers that legitimately exceed it.** No product file, save element or schema is touched, so a
  project loads and saves exactly as before (`src/core/EditLocks.cpp` persistence, `<edit-locks>`, unchanged) and no
  caller sees a new limit or check. The gates agree: `feature_check.py` -> `RESULT: PASS`, `GATE_EXIT=0` on
  1 changed file (this report) in `gate-feature-2.log`.
- **? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
  it.** `src/core/ControlCommandsRange.cpp:105-127` (`beginEdit`: `lockedTrack` at `:83-91`, refusal at `:114`,
  before `addUndoStep` at `:123-125`), `:254` (the ripple-'others' refusal), `:260` and `:271` (the only two call
  sites of `arrangement::deleteRange` / `cropToRange`, `src/core/ArrangementEdits.cpp:176` / `:186`), the helpers'
  contract in `include/ArrangementEdits.h:75-80` (geometry, not policy), and the registry's own pre-handler lock
  check at `ControlRegistry.cpp:483`. The run in Evidence 4 shows the trigger refused.

## Other findings

Not fixed here (outside this cluster, and each needs its own verdict):

- **`clip.delete` and the arranger's per-clip Delete shift locked clips on other tracks.** `range.delete` guards the
  tracks it does not cover (`ControlCommandsRange.cpp:254`) but the per-clip paths do not: `clip.delete` calls
  `arrangement::rippleAfterDelete` (`src/core/ControlCommandsClip.cpp:446`) and `ClipView::remove()` calls it too
  (`src/gui/clips/ClipView.cpp:309`). In `arrangement.modes` ripple `all`, `rippleAfterDelete`
  (`src/core/ArrangementEdits.cpp:361-366`) runs `shiftClipsFrom` (`:163-174`) over every song track with no lock
  check, so deleting one unlocked clip moves a locked clip on another track — the same class this finding describes,
  in a sibling path. Read from the code, not driven.
