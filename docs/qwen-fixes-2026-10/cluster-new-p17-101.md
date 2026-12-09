FIXED

Cluster new-p17-101 — Link ID zero is treated as an unlinked clip (`src/gui/clips/MidiClipView.cpp`).

## Verdict and cause

REAL at the allocator boundary, with an important correction to the finding's premise.

The `linkId() > 0` tests in `MidiClipView.cpp` are correct and are unchanged: 0 is the
documented unlinked sentinel, not a valid group. `include/Clip.h:218-219` ("0 when it is not
linked"), `include/ClipLinks.h:45` ("0 meaning \"unlinked\""), persistence in
`src/core/Clip.cpp:487-490` (the `link` attribute is written only when `m_linkId > 0`) and
`src/core/Clip.cpp:752-755` (load clamps to `max(0, ...)` and observes only `> 0`), and
`src/core/ClipLinks.cpp:86` (`group(...)` is empty for `id <= 0`) all say the same thing.
The single product caller that creates a group, `src/core/ControlCommandsClipLink.cpp:222-230`,
takes either the anchor's existing group or `ClipLinks::allocateGroupId()` and passes that
value to `setLinkId(...)` for the anchor and every newcomer.

The defect was in that allocator. Its contract (`include/ClipLinks.h:83-86`) is "A group id
no live group has used" from the project-scoped counter. The old body at
`src/core/ClipLinks.cpp:105-112` was:

```
const int id = ProjectIds::allocate();
return id > 0 ? id : 1;
```

`ProjectIds::allocate()` hands out 0 first (`src/core/ProjectIds.cpp:45,206-216`: `s_next`
starts at 0), so the first group from a counter at 0 was remapped to 1 — but 1 was not
consumed. The next `allocateGroupId()` therefore handed out 1 again, merging two distinct
link groups under one id. Every `linkId() > 0` consumer (linked labels/tool-tips at
`MidiClipView.cpp:140`, group checkpointing at `:67` and `:246`, Make Unique at `:337`,
the linked trim at `:503`, the chain marker at `:995`, the linked split at `:1050`, and the
core mirrors in `ClipLinks.cpp:220,271`) then treated those two groups as one group.

Fix (`src/core/ClipLinks.cpp:105-114`): skip the sentinel by allocating again, so the
remapped value is consumed:

```
int id = ProjectIds::allocate();
while (id <= 0) { id = ProjectIds::allocate(); }
return id;
```

No `MidiClipView.cpp` change was needed: with the allocator honouring its contract, no
group id is ever 0 or repeated, so the existing `> 0` checks remain the correct linked
predicate. Exhaustion does not spin: `ProjectIds::successorOf` saturates at `INT_MAX`
(`src/core/ProjectIds.cpp:66-69`), which is `> 0`, so the loop exits. Saved projects are
unaffected: a stored `link="1"` still loads as group 1, a stored/absent 0 still loads
unlinked, and only the counter-at-0 allocation sequence changes (second group is now 2
instead of a duplicate 1). Nothing is added to the audio thread (the allocator is called
from the `clip.link_create` control handler in `ControlCommandsClipLink.cpp:222-230`), no
control command is added, and undo behaviour is unchanged.

## Regression test

`tests/src/core/ClipLinkTest.cpp` — new slot `allocateGroupIdSkipsZeroWithoutRepeatingIt()`
(at the end of the class, after the docs slot). It saves `ProjectIds::next()`, calls
`ProjectIds::reset()` (counter 0, the state in which the bug fires), allocates two group
ids plus one ordinary id, restores the counter with `observeNext(...)` before asserting,
and requires both group ids `> 0`, distinct from each other, and distinct from the next
ordinary allocation. On the old code the first and second group ids are both 1.

## Commands run (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p17-101.r1/logs)

RED (test written before the fix):

```
cmake --build build --target ClipLinkTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?   EXIT=0
ctest -R ClipLinkTest --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?        EXIT=8
```

`test-1.log`: `FAIL! : ClipLinkTest::allocateGroupIdSkipsZeroWithoutRepeatingIt() 'first != second' returned FALSE`, `Totals: 21 passed, 1 failed`.

GREEN:

```
cmake --build build --target zene ClipLinkTest -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?   EXIT=0
ctest -R ClipLinkTest --output-on-failure > .../logs/test-2.log 2>&1; echo EXIT=$?              EXIT=0
cmake --build build --target ClipLinkPersistenceTest MidiClipLinkedEditTest MidiClipLinkedTransposeTest -j4 > .../logs/build-3.log 2>&1; echo EXIT=$?   EXIT=0
ctest -R "ClipLink|MidiClipLinked" --output-on-failure > .../logs/test-4.log 2>&1; echo EXIT=$?   EXIT=0
```

`test-4.log`: 4/4 passed (ClipLinkTest, ClipLinkPersistenceTest, MidiClipLinkedEditTest,
MidiClipLinkedTransposeTest). Note: an earlier family run (`test-3.log`, EXIT=8) was
"Not Run" for the three not-yet-built binaries, which is why `build-3.log` built them first.

Reverse-patch proof (procedure 4b):

```
git diff -- src/core/ClipLinks.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch; echo EXIT=$?   EXIT=0
cmake --build build --target ClipLinkTest -j4 > .../logs/build-4.log 2>&1; echo EXIT=$?                     EXIT=0
ctest -R ClipLinkTest --output-on-failure > .../logs/test-5.log 2>&1; echo EXIT=$?                          EXIT=8
git apply .../logs/fix.patch; echo EXIT=$?                                                                  EXIT=0
cmake --build build --target ClipLinkTest -j4 > .../logs/build-5.log 2>&1; echo EXIT=$?                     EXIT=0
ctest -R ClipLinkTest --output-on-failure > .../logs/test-6.log 2>&1; echo EXIT=$?                          EXIT=0
```

`test-5.log` (fix reversed): same `first != second` FAIL, `Totals: 21 passed, 1 failed`.
`test-6.log` (fix re-applied): `100% tests passed out of 1`.

Gates:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-101 > .../logs/gate-1.log 2>&1; echo EXIT=$?   EXIT=0
```

`gate-1.log`: all rows PASS (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`,
`check-namespace`, `no-tautology`, `doc-figures`, `complexity`, `file-length`), `RESULT: PASS`.
`src/core/ClipLinks.cpp` is already registered in `tests/fork-sources.txt:1731` and the test
file is already registered, so no list-file change was needed.

## Self-check

Answers to the ASK items from `submit_check.py` (pre-commit run, `submit-1.log`, EXIT=1 with
only "nothing committed yet" / working-tree items failing):

1. *Regression test FAILS with the product change reverted and PASSES with it.* Yes — the
   reverse-patch proof above: with `src/core/ClipLinks.cpp` reverted (`git apply -R
   fix.patch`, EXIT=0; rebuild EXIT=0) `ctest -R ClipLinkTest` was EXIT=8 with
   `allocateGroupIdSkipsZeroWithoutRepeatingIt() 'first != second' returned FALSE`;
   re-applying the patch (EXIT=0), rebuilding (EXIT=0), the same command was EXIT=0.
   The initial RED/GREEN pair (`test-1.log` EXIT=8, `test-2.log` EXIT=0) shows the same.
2. *Deterministic: no wall-clock timing, sleeps or races.* Yes. The test injects the one
   seam that matters, `ProjectIds::reset()` (counter = 0, `src/core/ProjectIds.cpp:218-224`),
   then calls the pure in-process allocator three times and restores the counter with
   `observeNext(...)` before asserting. No threads, timers, sleeps or audio were involved.
3. *Fix at the cause and complete: every caller and sibling checked.* The allocator in
   `src/core/ClipLinks.cpp:105-114` is the cause. A tree-wide search for
   `allocateGroupId` found exactly one product caller,
   `src/core/ControlCommandsClipLink.cpp:222-230` (anchor's group or
   `ClipLinks::allocateGroupId()`, then `setLinkId` on anchor and newcomers), plus tests;
   no other site remaps a counter value to 1. Every `linkId() > 0` / `<= 0` sibling was
   checked and stays consistent because 0 remains the unlinked sentinel: `Clip.h:218-233`,
   `Clip.cpp:487-490,752-755`, `ClipLinks.cpp:86,220,271`, the `MidiClipView.cpp` sites
   listed above (67, 140, 246, 337, 503, 995, 1050), and the control-command readers
   (`ControlCommandsClipLink*.cpp`, `ControlCommandsClip*.cpp`).
4. *No collateral damage.* Old projects load exactly as before: load/save code is untouched
   (`Clip.cpp:487-490` writes `link` only for `> 0`; `:752-755` loads absent/0 as unlinked
   and observes `> 0` ids), and `ClipLinkPersistenceTest` passed in the family run
   (`test-4.log`, EXIT=0). For every counter value except 0 the allocator returns exactly
   what it returned before (the `while` runs zero times); the only changed outcome is the
   counter-at-0 sequence, where the first group is still 1 and the second is now 2 instead
   of a duplicate 1. No new limit or check was added (`successorOf` saturation at
   `INT_MAX`, `ProjectIds.cpp:66-69`, means the loop cannot spin at exhaustion). Nothing
   was added to the audio thread, no control command was added, and undo paths are
   untouched (the change is inside the existing `clip.link_create` handler's allocator).
5. *ALREADY-FIXED / FALSE-POSITIVE evidence.* Not applicable — the verdict is FIXED. The
   intended contract the fix restores is `include/ClipLinks.h:83-86` ("A group id no live
   group has used") together with `include/Clip.h:218-219` (0 = unlinked); the old
   `src/core/ClipLinks.cpp` body violated the former while satisfying the latter.

No file under `src/gui` was changed (the diff is `src/core/ClipLinks.cpp` plus the test), so
no GUI screenshot/recording artifact applies; the GUI paths named in the finding were
exercised by `MidiClipLinkedEditTest`/`MidiClipLinkedTransposeTest`, which passed in
`test-4.log` (EXIT=0).

## Other findings

- Prior cluster 5554 (`docs/bunny-fixes-2026-10-05/core/batch-01.md:66-77`) closed the same
  wording as FALSE-POSITIVE on the strength of the old `id > 0 ? id : 1` line. That reasoning
  missed the non-consumption of 1, which is the defect fixed here; the `> 0` consumers were
  and are correct.
