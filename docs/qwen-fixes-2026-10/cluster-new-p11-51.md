FIXED

# Cluster new-p11-51: "Next" at the end of a setlist reopens the current project

## Verdict

REAL, and fixed at the cause. `session.setlist_go` clamped its index to the set at both ends
(`min(last, current + 1)` / `max(0, current - 1)`), so `next` on the last entry resolved to the entry
already open: the command reopened that project and reported success for a step that did not advance.
Both GUI callers already refuse the same steps, so the command was the odd one out, not the callers.

## Evidence (pre-fix code, file:line)

- `src/core/ControlCommandsSessionPerform.cpp:262-263` at HEAD (`git show HEAD:...`): the clamp
  `const int index = to == QLatin1String("previous") ? std::max(0, current - 1) :
  to == QLatin1String("next") ? std::min(static_cast<int>(items.size()) - 1, current + 1) : numeric ? named : -1;`
  followed by `:264`, which only rejects an index outside the set, so the clamped index always passes
  and the handler opens the entry already open and stores the same index again.
- The intended contract is in the two callers, which check the same arithmetic before they call:
  `src/gui/PerformView.cpp:505-523` (`stepSong`: `target = index ± 1`; `:518` returns when the target is
  past either end, "Past either end of the set there is no song to open") and
  `src/gui/SessionGridMenus.cpp:80-90` (`addSongStep`: "The same end-of-set check ... past either end
  there is nothing to open"). Both buttons are disabled at those ends (`PerformView.cpp:426-427`).
- The clamping was already flagged as the remaining half: `docs/qwen-fixes-2026-10/cluster-new-p14-220.md`
  fixed the GUI order and says "Not changed: `session.setlist_go` itself. Agents calling it directly still
  get the clamping". This cluster is that follow-up.
- Reproduced in this session: `SessionPerformTest` with the new test and the product file at HEAD fails
  at `'!atTheLast.ok' returned FALSE` after two successful `next` steps (`test-1-red.log`, EXIT=8).

## The fix

`src/core/ControlCommandsSessionPerform.cpp`:

- `:255` new `setlistTarget(to, current)`: a step is `current - 1` / `current + 1`; anything else is an
  index or -1. No clamping.
- `:268` new `noSetlistEntry(to, current, count)`: the refusal for a `to` that names no entry. A step past
  an end is `Refused` with a message that says so and gives the set's size
  (`"the setlist ends at entry 2 of 2: 'next' has no entry after the last"`, and the two `previous`
  messages); a name or index that is not in the set stays `InvalidArgs` (`"no setlist entry sideways"`).
- `:291-292` `setlistGo` uses the two helpers; the rest of the handler (project.open through its own
  handler, the index stored in the preference) is untouched.

Behaviour, end to end:

1. `next` on the last entry: fails `Refused`, nothing is opened, the index and the open project stay.
2. `previous` on the first entry: fails `Refused`, nothing is opened. (Before: reopened the first.)
3. `previous` when the set has not started (index -1): fails `Refused`. (Before: clamped to 0 and opened
   the first entry.) This is the same arithmetic both GUI callers already apply, so all three paths now
   agree for every state, including this one.
4. A numeric index outside the set, or a name that is no entry: still `InvalidArgs` (unchanged; the
   existing `theSetlistOpensItsProjects` asserts it for `"4"`).
5. An empty setlist: still `NotFound` (unchanged).
6. A stale index beyond the set (only reachable by editing the preference by hand) now refuses instead of
   silently reopening the last entry. No caller in the tree passes an index.

No command was added or removed (`session.*` ids unchanged, the ControlCommandsSnapshot canary is not
touched), no header or ABI changed, and the handler writes the preference only on success, so a refused
step leaves the config exactly as it was.

## The regression test

`tests/src/core/SessionPerformTest.cpp:313` `aSetlistStepPastEitherEndIsRefused()`, with the helper
`setlistIndex()` at `:56`. It saves two real projects into a `QTemporaryDir`, sets the setlist to them and
drives `session.setlist_go` through `ControlRegistry::invoke` (the same entry the socket and the GUI use),
checking for each step the reply, its `errorKind`, that the message names the refused step, the stored
index and `Song::projectFileName()`:

- normal: `next` opens entry 0 then entry 1 (index and project file each time); `previous` opens entry 0 again;
- exhaustion (the reported bug): `next` on entry 1 of 2 is refused, index still 1, the second project still
  open; `previous` on entry 0 is refused the same way; `previous` before the start is refused; a one-entry
  set opens with `next` and then refuses the step past it;
- failure: `"2"` and `"sideways"` stay `InvalidArgs`;
- reconfiguration: `session.setlist` with new items resets the index to -1 and `next` opens entry 0 again.

Deterministic: no sleeps, timers or wall-clock checks; the only inputs are two files it writes itself in a
`QTemporaryDir`, and every assertion is synchronous on the command's reply.

## Test matrix

| Path | Case | Expected | Result |
| --- | --- | --- | --- |
| normal | next from -1, then from 0 | opens entry 0, then entry 1 | passes |
| normal | previous from 1 | opens entry 0 | passes |
| exhaustion | next on the last entry | `Refused`, index and project unchanged | failed before the fix, passes after |
| exhaustion | previous on the first entry | `Refused`, unchanged | passes |
| exhaustion | previous, set not started | `Refused`, index -1 | passes |
| exhaustion | one-entry set: next, then next | opens entry 0, then `Refused` | passes |
| failure | index `"2"` of 2, name `"sideways"` | `InvalidArgs` (unchanged) | passes |
| failure | empty setlist | `NotFound` (unchanged, existing test) | passes |
| reconfiguration | `session.setlist` with new items | index -1, next opens entry 0 | passes |
| audio thread | handler is control-thread only | no audio-path code touched | not applicable by construction |
| undo | `setlist_go` stores an index without an undo step (pre-existing) | refusal writes nothing, no step added or removed | unchanged |
| platform | .cpp only, `QStringLiteral`/`QLatin1String`/`QString::arg`, no Qt-6-only API | rebuild every target that includes it | `zene`, `SessionPerformTest`, `PerformViewTest` rebuilt |

Prerequisites confirmed before editing: `SessionPerformTest` is registered (its `add_test` entry is in
`build/tests/CTestTestfile.cmake`), the target builds, the product file is already registered as a fork
source (`feature_check`'s fork-sources gate passes), and the test file already exists for this area.

## Commands and exit codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p11-51.r1/logs/`. Build and test commands were run
from the worktree and from `build/tests` respectively; every build used `-j4`.

| # | Command | Exit | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target SessionPerformTest -j4` (test added, product at HEAD) | 0 | build-1-red.log |
| 2 | `ctest -R '^SessionPerformTest$' --output-on-failure` | **8** | test-1-red.log |
| 3 | `cmake --build build --target zene SessionPerformTest PerformViewTest -j4` (fix in) | 0 | build-2-green.log |
| 4 | `ctest -R '^SessionPerformTest$' --output-on-failure` | 0 | test-2-green.log |
| 5 | `./SessionPerformTest` in `build/tests` | 0 | test-3-green-direct.log |
| 6 | `ctest -R '^PerformViewTest$' --output-on-failure` (the GUI caller) | 0 | test-4-performview-green.log |

RED output (2): `FAIL!  : SessionPerformTest::aSetlistStepPastEitherEndIsRefused() '!atTheLast.ok' returned
FALSE. ('next' on the last entry must not report success)`, `Loc: [../../tests/src/core/SessionPerformTest.cpp(332)]`,
`Totals: 13 passed, 1 failed, 0 skipped`. GREEN (5): `Totals: 14 passed, 0 failed, 0 skipped`.

Step 4b, proving the test catches the bug (product file only, never the test):

| # | Command | Exit | Log |
| --- | --- | --- | --- |
| 7 | `git diff -- src/core/ControlCommandsSessionPerform.cpp > .../logs/fix.patch` (56 lines) | 0 | fix.patch |
| 8 | `git apply -R .../logs/fix.patch` | 0 | - |
| 9 | `cmake --build build --target SessionPerformTest -j4` | 0 | build-3-reverted.log |
| 10 | `ctest -R '^SessionPerformTest$' --output-on-failure` | **8** | test-5-red-proof.log |
| 11 | `git apply .../logs/fix.patch` | 0 | - |
| 12 | `cmake --build build --target zene SessionPerformTest -j4` | 0 | build-4-reapplied.log |
| 13 | `ctest -R '^SessionPerformTest$' --output-on-failure` | 0 | test-6-green-proof.log |

RED again at 10: `'!atTheLast.ok' returned FALSE`, `Loc: [...SessionPerformTest.cpp(332)]`,
`Totals: 13 passed, 1 failed, 0 skipped`. GREEN at 13: `100% tests passed out of 1`.

## Gates

`FEATURE_CHECK_LOG_DIR=<log folder>/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
(`gates-1.log`; unpiped exit code of the command: `EXIT=0`):

```
feature-check kads-new-p11-51 (base 34b5e30a2, 2 changed files; ...)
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

## Files committed

- `src/core/ControlCommandsSessionPerform.cpp` (the fix)
- `tests/src/core/SessionPerformTest.cpp` (the regression test)
- `docs/qwen-fixes-2026-10/cluster-new-p11-51.md` (this report)

No new file was created under `src/`, `include/` or `tests/`, so neither `tests/fork-sources.txt` nor
`tests/upstream-modifications.txt` needs an entry; both changed source files are already registered
(the fork-sources gate passes).

## Self-check

1. **The regression test fails with the product change reverted and passes with it (exit codes).** Yes,
   and it was run both ways this session: reverted, `ctest` EXIT=8 (`test-5-red-proof.log`: `'!atTheLast.ok'
   returned FALSE`, `Loc: SessionPerformTest.cpp(332)`), restored, `ctest` EXIT=0 (`test-6-green-proof.log`),
   plus the direct run `Totals: 14 passed, 0 failed, 0 skipped` (`test-3-green-direct.log`). The first RED
   before any fix (`test-1-red.log`, EXIT=8) shows the same single failure, so the test was red for the
   bug and not for a build or environment reason.
2. **The test is deterministic: no wall-clock timing, sleeps or races.** It has no `QTest::qWait`, no
   timer, no `QTRY_*`, no thread: it writes two project files itself into a `QTemporaryDir` and asserts on
   each command's reply and on the config the command reads back through `session.setlist`. The only
   state is the setlist preference and `Song::projectFileName()`, both set by the calls under test.
3. **The fix is at the cause and complete: every caller and sibling checked.** The cause is the clamp in
   `setlistGo`, which is gone. Callers: `PerformView::stepSong` (`src/gui/PerformView.cpp:505-523`)
   and `SessionGridMenus::addSongStep` (`src/gui/SessionGridMenus.cpp:80-90`) already refuse past either
   end before calling, so they never see the new refusal and their behaviour is unchanged
   (`PerformViewTest` EXIT=0); `PerformViewTest.cpp:100` and `PerformViewTest`'s setlist helpers use
   numeric indexes only, and those keep their meaning; `CollabPolicy.cpp:101` and
   `ControlReversibilityTableDevices.cpp:253` name the id, not its index arithmetic. Sibling commands:
   the file's other six commands do not step a list (`session.setlist` resets the index; `set_playlist`
   chains scenes, whose last-step Stop/loop is its documented contract; release/jump/capture/launch_group
   take a cell). The group has 43 commands; none other reads the setlist index.
4. **No collateral damage.** No limit or check was added, and the two `InvalidArgs` and the `NotFound`
   replies are unchanged, so an explicit index past the end is still a bad argument, not a set end. The
   preference format is untouched (same JSON keys, same values), so an old saved setlist loads as before;
   nothing outside `setlistGo` changed. The one behaviour removed is the silent reopen at either end,
   which is the bug; a stale index stored by hand now refuses instead of reopening the last entry (no
   in-tree caller passes one).
5. **The verdict is REAL, so no ALREADY-FIXED/FALSE-POSITIVE evidence is needed.** The pre-fix code is
   quoted above from `git show HEAD:src/core/ControlCommandsSessionPerform.cpp:262-264` and the RED run
   shows the defect in behaviour.
6. **Realtime, undo, commands.** The handler runs on the control thread behind `ControlRegistry::invoke`;
   no process/render code, play handle or mixer path is touched, and nothing is added to an audio-path
   function. `setlist_go` still stores the index without an undo step (it opens a project, which is
   irreversible and already classified so); a refused step stores nothing, so undo depth after a refusal
   is what it was, and no undo step was added or removed. No command was added, changed in id, or
   re-described, so the ControlCommandsSnapshot canary and the commands snapshot are untouched.
7. **Portability.** `ControlCommandsSessionPerform.cpp` only uses `QStringLiteral`, `QLatin1String`,
   `QString::arg` and `QJson*`, all Qt 5.15-safe; no header changed, so no target outside the two built
   here includes anything new.

## Other findings

- `docs/qwen-fixes-2026-10/cluster-new-p14-220.md` still records the clamping as an open item for the
  owner. It is a historical report and was not edited; this report closes it.
- The same earlier report mentions an unexplained crash on a second project load in `PerformViewTest`
  (`Song::clearProject` running a queued `TrackView` lambda). Not investigated here: the new core test
  loads two projects per run and the binary ran five times in this session (two RED, three GREEN) without
  a crash.
