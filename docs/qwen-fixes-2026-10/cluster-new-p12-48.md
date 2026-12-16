FALSE-POSITIVE

# new-p12-48: "A linked clip with link ID 0 is split as if it were unlinked"

The finding claims `vca.edit_split` at `src/core/ControlCommandsVcaEditMore.cpp:162` uses a
`linkId() > 0` check that treats ID 0 as the no-link sentinel, even though "IDs can start at 0",
so a clip in the first linked group is split alone. Verified on this branch (base
`be86a89e2f`, `050/m0-train-68`): the defect does not exist. Link ID 0 is the designed
unlinked sentinel everywhere, and no code path can hand out 0 as a group ID.

## The cited line no longer does what the finding says

`src/core/ControlCommandsVcaEditMore.cpp:157-162`:

```cpp
//! clip.split's own sequence (ClipView::splitClip) on one locked clip: checkpoint the track, then cut this instance.
void cutLockedClip(const Locked& entry, tick_t at)
{
	entry.track->addJournalCheckPoint();
	arrangement::splitClipAlone(entry.clip, at);
}
```

There is no `linkId()` check at all: every locked clip under the cut is split per-instance,
for every link ID, by design. This matches the owner ruling recorded at
`include/ClipLinks.h:65-68` ("Trims, resizes and splits edit only the selected instance")
and `src/core/ArrangementEdits.cpp:60-65` (`splitClipAt` delegates to `splitClipAlone`;
the clone keeps the same link id, so both pieces show the shared content through their
windows). The existing test `aLockedSplitLeavesLinkedPeersOutsideTheLockWhole`
(`tests/src/core/LinkedClipGroupEditsTest.cpp:283`) pins exactly this: a VCA-locked split
cuts only the locked clips; linked peers outside the lock keep their windows, and one
`control.undo` restores 4 clips.

## Link ID 0 is never a valid group ID

- `include/ClipLinks.h:45`: "`Clip::linkId()` is an int on the clip, 0 meaning
  \"unlinked\"". `include/ClipLinks.h:74`: `group()` is "Empty for `linkId <= 0`".
- `src/core/ClipLinks.cpp:86`: `if (linkId <= 0) { return members; }` — `group(0)` is empty.
- `src/core/ClipLinks.cpp:105-112`: `allocateGroupId()` — "Never 0: 0 is \"unlinked\"" —
  returns `id > 0 ? id : 1`, so even the first allocation from a fresh counter (raw 0)
  is remapped to 1. The reporter's "IDs can start at 0" is `ProjectIds::allocate()`
  (`src/core/ProjectIds.cpp:45` `int s_next = 0;`, `:206-216` returns `s_next`), which
  link groups never call directly.
- New-group allocation: `src/core/ControlCommandsClipLink.cpp:222-224` uses
  `anchor.clip->linkId() > 0 ? anchor.clip->linkId() : ClipLinks::allocateGroupId()`.
- Persistence: `src/core/Clip.cpp:487` writes `link` only `if (m_linkId > 0)`;
  `src/core/Clip.cpp:772-776` loads `max(0, ...)` and observes only `> 0`. A saved
  `link="0"` therefore loads as unlinked and resaves without the attribute.
- Detach: `src/core/ControlCommandsClipLink.cpp:277-278` does `setLinkId(0)`,
  confirming 0 is the detached/unlinked state.
- Siblings agree: `src/core/ClipLinks.cpp:220` `mirrorContent` refuses
  `linkId() <= 0`; `:271` `mirrorPresentation` refuses `linkId() <= 0`;
  `src/tracks/MidiClip.cpp:197` mirrors only `if (linkId() > 0)`.

Treating 0 as a valid group would merge every unlinked clip (all default to
`m_linkId 0`) into one giant group and break saved-project compatibility at all of
the sites above. No product change is warranted.

## Evidence runs (this session)

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-48.r1/logs/`.

| Step | Command | Exit | Log |
|---|---|---|---|
| Build test target (baseline) | `cmake --build build --target LinkedClipGroupEditsTest > .../build-1.log 2>&1` | 0 | `build-1.log` |
| Baseline test run | `ctest -R '^LinkedClipGroupEditsTest$' --output-on-failure > .../test-1.log 2>&1` (from `build/tests`) | 0 (1/1 passed) | `test-1.log` |
| Build with new contract test | `cmake --build build --target LinkedClipGroupEditsTest > .../build-2.log 2>&1` | 0 | `build-2.log` |
| Test with contract test (current product) | `ctest -R '^LinkedClipGroupEditsTest$' --output-on-failure > .../test-2.log 2>&1` | 0 (1/1 passed) | `test-2.log` |
| Mutation: remove the remap in `allocateGroupId()` (`return id > 0 ? id : 1;` → `return id;`), rebuild | `cmake --build build --target LinkedClipGroupEditsTest > .../build-4-mutant.log 2>&1` | 0 | `build-4-mutant.log` |
| Mutation RED on the new slot | `./LinkedClipGroupEditsTest linkIdZeroIsTheUnlinkedSentinelNeverAValidFirstGroup > .../test-4-mutant-red.log 2>&1` | 1 — `FAIL! ... 'first > 0' returned FALSE. (allocateGroupId() handed out the 0 sentinel)` | `test-4-mutant-red.log` |
| Restore product file byte-for-byte from backup; rebuild | `cmake --build build --target LinkedClipGroupEditsTest > .../build-5-green.log 2>&1` | 0 | `build-5-green.log` |
| GREEN full test | `ctest -R '^LinkedClipGroupEditsTest$' --output-on-failure > .../test-5-green.log 2>&1` | 0 (1/1 passed) | `test-5-green.log` |
| GREEN new slot alone | `./LinkedClipGroupEditsTest linkIdZeroIsTheUnlinkedSentinelNeverAValidFirstGroup > .../test-6-green-slot.log 2>&1` | 0 (`PASS ... Totals: 3 passed, 0 failed`) | `test-6-green-slot.log` |
| Family: build the four sibling binaries | `cmake --build build --target ClipLinkTest ClipLinkPersistenceTest LinkedClipEditsTest VcaGroupTest > .../build-6-family.log 2>&1` | 0 | `build-6-family.log` |
| Family run | `ctest -R 'LinkedClipGroupEditsTest\|LinkedClipEditsTest\|ClipLinkTest\|ClipLinkPersistenceTest\|VcaGroupTest' --output-on-failure > .../test-8-family.log 2>&1` | 0 (5/5 passed) | `test-8-family.log` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../gate-1.log 2>&1` | 0 (8/8 PASS) | `gate-1.log` |

Note on the first mutation attempt (`build-3-mutant.log` / `test-3-mutant-red.log`,
exit 0): with only the relative `first > 0` assertion, the slot passed under the
mutation because the counter was already above 0 mid-suite, so the raw value was
positive anyway. The test was then strengthened to reset the counter to 0 first
(`ProjectIds::reset()`, the same seam `Song::loadProject` uses at
`src/core/Song.cpp:2218`) and restore it with `observeNext()` before asserting;
that version fails under the mutation (`test-4-mutant-red.log`, exit 1) and passes
restored (exit 0). No product code changed in the final state: `git diff --stat`
shows only `tests/src/core/LinkedClipGroupEditsTest.cpp` (+31 lines).

## Change

One new test slot in `tests/src/core/LinkedClipGroupEditsTest.cpp:252-280`,
`linkIdZeroIsTheUnlinkedSentinelNeverAValidFirstGroup`, plus `#include "ProjectIds.h"`.
It asserts deterministically: `group(0)` and `group(-1)` are empty; a clip linked via
`clip.link_create` reports a positive ID and a 2-member group with `group(0)` still
empty; and with the counter reset to 0, `allocateGroupId()` returns `> 0` (the remap).
The test file was already registered at `tests/fork-sources.txt:2982` and
`tests/all-sources.txt:3137`, and `tests/CMakeLists.txt:213` already lists it, so no
registration change was needed (gates confirm: fork-sources PASS, all-sources PASS).

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it
  (exit codes).** There is no product change to revert (FALSE-POSITIVE); the
  equivalent proof is the mutation run above: removing the `id > 0 ? id : 1` remap
  in `ClipLinks::allocateGroupId()` makes the new slot fail (exit 1,
  `test-4-mutant-red.log`); restoring it passes (exit 0, `test-5-green.log`,
  `test-6-green-slot.log`). The first, weaker form of the test passed under the
  mutation (`test-3-mutant-red.log`, exit 0); it was strengthened to reset the
  counter to 0 so the raw allocation really is the sentinel, and re-proven RED/GREEN.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It uses only
  synchronous calls (`clip.link_create`, `ClipLinks::group/groupOf`,
  `ProjectIds::reset/observeNext`, `ClipLinks::allocateGroupId()`) and restores the
  counter before asserting, so neither timing nor slot ordering can affect it.
- **The fix is at the cause and complete: every caller and sibling of what you
  changed was checked.** No product code changed. All siblings of the sentinel were
  read and agree: `group()` (`ClipLinks.cpp:86`), `mirrorContent` (`:220`),
  `mirrorPresentation` (`:271`), save/load (`Clip.cpp:487,772`), detach
  (`ControlCommandsClipLink.cpp:277`), group creation (`:222-224`), and the GUI
  guards (`MidiClipView.cpp`, `ClipView.cpp`). Family suite green (5/5,
  `test-8-family.log`).
- **No collateral damage.** Only a test slot was added; no product behaviour,
  serialization, or command surface changed. `fork-sources`, `all-sources-reproduce`,
  `no-upstream-regression`, `doc-figures` gates all PASS (`gate-1.log` exit 0).
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the
  intended contract that shows it.** FALSE-POSITIVE. `include/ClipLinks.h:45`
  (0 = unlinked) and `:65-68` (splits are per-instance); `ClipLinks.cpp:86`
  (empty group for `<= 0`) and `:105-112` (never hands out 0);
  `ControlCommandsVcaEditMore.cpp:157-162` (no link check in `cutLockedClip` at
  all); `Clip.cpp:487,772` (persistence treats 0 as absent).
- **Each edit is ONE undo step, and every new or changed command has an honest
  reversibility class.** No commands added or changed. The existing locked-split
  test already asserts `undoDepth() == depth + 1` and one `control.undo` restoring
  4 clips; it still passes.

## Other findings

None. (The latent quirk noted by the scout — `allocateGroupId()` mapping a raw 0 to
1 could hand out 1 twice if called twice while the counter sits at 0 — is
unreachable in practice because `allocate()` advances the counter past 0 on the
first call; not fixed here, as it is outside this finding.)
