FIXED

`InlineAutomation::loadSettings()` now clears the model's clip when the loaded
element carries no `<automationclip>`, so a model loaded in place drops the
curve it had instead of keeping it and saving it again.

## The defect (decision: REAL)

Before the change, `InlineAutomation::loadSettings()` only acted when both
elements were present:

- [src/core/InlineAutomation.cpp:50](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-183/src/core/InlineAutomation.cpp#L50):
  `loadSettings()` looked up `<automationclip>` and its `<detuning>` child and
  returned without touching the model when either was missing. There was no
  branch for "the element says this model has no automation".
- The stale curve is then still live and still saved: `hasAutomation()`
  ([include/InlineAutomation.h:60](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-183/include/InlineAutomation.h#L60))
  keeps returning true for the retained time map, and `saveSettings()`
  ([src/core/InlineAutomation.cpp:33](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-183/src/core/InlineAutomation.cpp#L33))
  writes `<automationclip>` again on the next save - exactly the "remains
  active and can be saved again" in the finding.
- The class is a `Model`, so `loadSettings()` is its load contract: after a
  load the model must hold the element's state, absent parts included. Its own
  sibling in this hierarchy already does that:
  `AutomationClip::loadSettings()` replaces the live state instead of appending
  (`clearObjects(); m_idsToResolve.clear(); clear();`,
  [src/core/AutomationClip.cpp:1279](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-183/src/core/AutomationClip.cpp#L1279))
  and resets an absent attribute
  ([src/core/AutomationClip.cpp:1296](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-183/src/core/AutomationClip.cpp#L1296)).

Reachability, stated honestly: the only caller in the tree is
`Note::loadSettings()`
([src/core/Note.cpp:780](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-183/src/core/Note.cpp#L780)),
and every product load builds a fresh `Note` (`MidiClip::loadSettings()` creates
them at
[src/tracks/MidiClip.cpp:535](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-183/src/tracks/MidiClip.cpp#L535),
the piano roll's ghost/paste path at
[src/gui/editors/PianoRoll.cpp:646](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-183/src/gui/editors/PianoRoll.cpp#L646)),
so no current project-open flow reloads an `InlineAutomation` in place. The
defect is on the class's public load contract, not on a path a project file
drives today; it also means the change cannot alter how any existing project
loads (a fresh model has no clip, so the reset branch does nothing).

## The fix

[src/core/InlineAutomation.cpp:60](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-183/src/core/InlineAutomation.cpp#L60)
and
[src/core/InlineAutomation.cpp:64](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-183/src/core/InlineAutomation.cpp#L64):
a successful clip load returns early, and otherwise - only when the model
already owns a clip - the clip's points are cleared with
`AutomationClip::clear()`.

- The clip OBJECT is kept, so pointers an editor or a play handle holds stay
  valid, and the model stays its registered target: `clear()` empties the time
  map only, leaving `m_objects` and `liveTarget()` untouched
  ([src/core/AutomationClip.cpp:1534](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-183/src/core/AutomationClip.cpp#L1534)).
- A model that never had a clip is left without one: `automationClip()` is the
  only creator ([include/InlineAutomation.h:85](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-183/include/InlineAutomation.h#L85)),
  and the reset branch never calls it. Without that guard, every control saved
  without automation would grow a clip on load.
- No header change, no new command, no undo step. `loadSettings()` is a
  control-thread function; the only new call, `AutomationClip::clear()`, takes
  the clip's already-recursive `m_clipMutex` and emits `dataChanged()`, which is
  what `AutomationClip::loadSettings()` itself does. Nothing runs on the audio
  thread.
- Registration: inherited file `src/core/InlineAutomation.cpp` is declared, with
  its reason, in `tests/upstream-modifications.txt` (last line).

## Regression test

Both in `AutomationTrackTest`
([tests/src/tracks/AutomationTrackTest.cpp:359](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-183/tests/src/tracks/AutomationTrackTest.cpp#L359)):

- `testLoadAbsentAutomationClearsInlineAutomation` - the reported case: a
  `DetuningHelper` with a two-point curve, loaded from an element without
  `<automationclip>`. It checks the curve is gone, the clip object identity is
  unchanged, the model is still the clip's single object, and a re-save writes
  no `<automationclip>`.
- `testLoadPresentAutomationKeepsInlineAutomation` - the normal path: an element
  that carries the curve still loads it into a model that has none, and a model
  loaded from a plain element gains no automation.

Test matrix: normal path = the second test; failure/absence path = the first
test; exhaustion/reconfiguration = not applicable (this path has no queue,
budget or reconfiguration); audio-thread constraints = not applicable
(`loadSettings()` is control-thread only); supported platforms = plain Qt Core
(`QDomDocument`, no Qt-6-only API), so Qt 5.15/MSVC builds see the same code.
The test is deterministic: an in-memory `QDomDocument`, explicit ticks
(`TimePos(0)`, `TimePos(48)`), no timers, sleeps, threads or wall clock.

## Commands and exit codes

All logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-183.r1/logs`. In the table,
`.../logs` abbreviates that folder; every other word is the command as run. The
exit code is the one in its log.

| Step | Command (cwd) | Exit |
|---|---|---:|
| RED build | `cmake --build build --target AutomationTrackTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$? >> .../logs/build-1.log` (worktree) | 0 |
| RED test, new test fails | `ctest -R AutomationTrackTest --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$? >> .../logs/test-1.log` (`build/tests`) | 8 |
| GREEN build (fix) | `cmake --build build --target zene AutomationTrackTest -j4 > .../logs/build-2.log 2>&1; rc=$?; echo EXIT=$rc >> .../logs/build-2.log; exit $rc` (worktree) | 0 |
| GREEN test | `ctest -R AutomationTrackTest --output-on-failure > .../logs/test-2.log 2>&1; rc=$?; echo EXIT=$rc >> .../logs/test-2.log; exit $rc` (`build/tests`) | 0 |
| The two new tests by name | `./AutomationTrackTest testLoadAbsentAutomationClearsInlineAutomation testLoadPresentAutomationKeepsInlineAutomation > .../logs/test-3-named.log 2>&1; echo EXIT=$?` (`build/tests`) | 0 |
| Save + reverse product patch | `git diff -- src/core/InlineAutomation.cpp > .../logs/fix.patch; rc1=$?; git apply -R .../logs/fix.patch; rc2=$?; echo "DIFF_EXIT=$rc1 REVERSE_EXIT=$rc2"` (worktree) | `DIFF_EXIT=0 REVERSE_EXIT=0` |
| Reverted build | `cmake --build build --target zene AutomationTrackTest -j4 > .../logs/build-3.log 2>&1; rc=$?; echo EXIT=$rc >> .../logs/build-3.log; exit $rc` (worktree) | 0 |
| Reverted test, expected RED | `ctest -R AutomationTrackTest --output-on-failure > .../logs/test-4.log 2>&1; rc=$?; echo EXIT=$rc >> .../logs/test-4.log; exit $rc` (`build/tests`) | 8 |
| Restore product patch | `git apply .../logs/fix.patch; echo APPLY_EXIT=$?` (worktree) | 0 |
| Restored build | `cmake --build build --target zene AutomationTrackTest -j4 > .../logs/build-5.log 2>&1; rc=$?; echo EXIT=$rc >> .../logs/build-5.log; exit $rc` (worktree) | 0 |
| Restored test, GREEN | `ctest -R AutomationTrackTest --output-on-failure > .../logs/test-6.log 2>&1; rc=$?; echo EXIT=$rc >> .../logs/test-6.log; exit $rc` (`build/tests`) | 0 |
| Collateral targets build | `cmake --build build --target AutomationModesTest NoteCurvesAcrossTest NotePlaybackTest SlideNotesTest MidiProbabilityPersistenceTest InstrumentTrackRenderPathTest MixerStripTest -j4 > .../logs/build-7.log 2>&1; rc=$?; ...` (worktree) | 0 |
| Collateral family | `ctest -R "^(AutomationModesTest\|NoteCurvesAcrossTest\|NotePlaybackTest\|SlideNotesTest\|MidiProbabilityPersistenceTest\|InstrumentTrackRenderPathTest\|MixerStripTest)$" --output-on-failure > .../logs/test-9.log 2>&1; ...` (`build/tests`) | 0 |
| Gates (first run) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gate-1.log 2>&1; rc=$?; echo EXIT=$rc >> .../logs/gate-1.log; exit $rc` | 0 |
| Gates (on the committed tree, report included) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gate-2.log 2>&1; rc=$?; echo EXIT=$rc >> .../logs/gate-2.log; exit $rc` | 0 |

What the failing runs printed (the same assertion both times):

```
FAIL!  : AutomationTrackTest::testLoadAbsentAutomationClearsInlineAutomation() '!helper.hasAutomation()' returned FALSE. (the load kept automation the element does not carry)
   Loc: [../../tests/src/tracks/AutomationTrackTest.cpp(376)]
Totals: 17 passed, 1 failed, 0 skipped, 0 blacklisted, 496ms   (test-1.log)
Totals: 17 passed, 1 failed, 0 skipped, 0 blacklisted, 493ms   (test-4.log)
```

The gate table (`gate-1.log`, before the report was written):

```
feature-check kads-new-p9-183 (base 3f0657056, 3 changed files; logs in .../build/feature-check)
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

The same check re-run on the committed tree, report included (`gate-2.log`):

```
feature-check kads-new-p9-183 (base 3f0657056, 4 changed files; logs in .../build/feature-check)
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

- `src/core/InlineAutomation.cpp`
- `tests/src/tracks/AutomationTrackTest.cpp`
- `tests/upstream-modifications.txt`
- `docs/qwen-fixes-2026-10/cluster-new-p9-183.md`

## Self-check

Answers to every ASK item of `submit_check.py` for this unit.

1. **The regression test FAILS with the product change reverted and PASSES with
   it (exit codes).** Reverted: `git apply -R fix.patch` (`REVERSE_EXIT=0`),
   rebuild `build-3.log` EXIT=0, `ctest` `test-4.log` **EXIT=8** with
   `'!helper.hasAutomation()' returned FALSE`. Restored: `git apply fix.patch`
   (`APPLY_EXIT=0`), rebuild `build-5.log` EXIT=0, `ctest` `test-6.log`
   **EXIT=0**.
2. **The test is deterministic: no wall-clock timing, sleeps or races.** It
   builds one in-memory `QDomDocument`, puts two nodes at fixed ticks
   (0 and 48) and compares values; no timers, event loops, threads or dates are
   involved, and no test seam is needed because nothing asynchronous is read.
3. **The fix is at the cause and complete.** The cause is the missing
   reset-on-absence branch in `InlineAutomation::loadSettings()`, now added. Its
   one caller (`Note::loadSettings()`,
   [src/core/Note.cpp:780](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-183/src/core/Note.cpp#L780))
   is unchanged and still decides when to call it; its sibling
   `AutomationClip::loadSettings()` already resets (`clear()` +
   `clearObjects()`), and this fix follows it while keeping the object list, as
   an inline clip's target is the model itself. `saveSettings()` is now
   symmetric: no curve, no element. `MidiClip`/`PianoRoll` note loads build
   fresh notes, so they keep loading exactly as before.
4. **No collateral damage.** The reset runs only when `m_autoClip != nullptr`;
   a control loaded from a file (the only case a project drives) has no clip, so
   no branch changes for it and old projects load and save as before - that is
   structural from the guard, and the note/mixer load paths in `test-9.log`
   (7/7, EXIT=0) were re-run to confirm.
   `AutomationClip::clear()` keeps `m_objects`/`liveTarget()`, so no caller sees
   a dangling clip. Evidence: the automation/note/mixer family
   (`test-9.log`, 7/7, EXIT=0) and all gates (`gate-1.log`, EXIT=0).
5. **A not-real verdict would need the code or the contract** - not applicable:
   the verdict is FIXED, and the evidence is cited above.

## Other findings

- `ctest -R "Note|Automation"` in this build tree reports most tests "Not Run"
  because their binaries are not built here (`test-7.log`); the ones built were
  then built and run explicitly (`build-7.log`, `test-9.log`).
  `NoteCanvasComplexityGate` fails in this environment with
  `complexity-gate: lizard is not installed - run: pip install lizard`
  (`test-7.log`), which is the environment, not this change.
- `Note::loadSettings()`
  ([src/core/Note.cpp:780](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-183/src/core/Note.cpp#L780))
  skips the detuning load entirely when the note element has no child nodes, so
  a `Note` object reloaded in place would keep its detuning helper. No caller
  does that today (notes are always built fresh on load), it is a different
  function from the one this cluster names, and it is left unchanged here.
