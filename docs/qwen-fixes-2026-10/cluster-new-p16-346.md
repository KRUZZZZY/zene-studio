FIXED

# Cluster new-p16-346 — the clip-link `clips` list: quadratic duplicate check, no size bound

## Finding and verdict

Finding: `readClipList` (`include/ControlClipLinkSupport.h:190` historically) checked duplicates
with `QStringList::contains` per entry and had no list-size bound, so a large unique `clips` array
cost quadratic string comparisons before the ids were resolved.

**REAL** on this branch. Evidence seen in this session:

- The whole reader was `include/ControlClipLinkSupport.h:174-212` before the fix. At the base commit
  it held the ids in a `QStringList` (`git show 8e48d6bd35:include/ControlClipLinkSupport.h`, line 190)
  and tested `if (seen.contains(id))` for every entry (`:201`) — a linear scan per entry, i.e. n(n-1)/2
  `QString` comparisons for n unique ids.
- Sole caller: `src/core/ControlCommandsClipLink.cpp:217` (`clip.link_create`), which calls the
  reader BEFORE it resolves any id (`:219`), so the quadratic work happens for every request,
  whether or not the ids name live clips.
- The transport does not bound the array: a request line over
  `ControlServer::MaxRequestLineBytes` (`include/ControlServer.h:89` = `1024 * 1024`) is refused at
  `src/core/ControlServer.cpp:402`; 1 MiB still fits ~80 000 short ids (`"clip-12345",` is 13 bytes),
  i.e. ~3.2e9 comparisons in one request. That matches the finding's "hundreds of millions" for the
  smaller lists it describes.
- The argument schema does not bound it either: `clips` is declared `arrayProperty()` with no item
  schema and no length (`src/core/ControlCommandsClipLink.cpp:193`).

## Fix (product change)

`include/ControlClipLinkSupport.h` only:

- `:177` — `constexpr int MaxClipListIds = 4096;`, with the reason (the ids are the per-entry work a
  client can amplify; the 1 MiB request-line cap is not a bound on them). 4096 is far above any
  group a project is worked in and far below what one request can carry.
- `:204-210` — the reader refuses a longer array, `ControlErrorKind::InvalidArgs`, before any id is
  read, so it writes nothing into the caller's vector (the reader's existing contract).
- `:211` — `QSet<QString> seen;` replaces the `QStringList`, and `:223/:229` test then insert, so the
  duplicate check is O(1) per id instead of a scan. The order of `parsed` (the reported list) and the
  typed refusals for empty / non-string / duplicate are unchanged, message for message.
- `#include <QStringList>` was only there for `seen` (checked: it has no other use in the header) and
  became `#include <QSet>`. Every target that includes the header was rebuilt (below).

No serialized field, no save format, no command id, no schema and no description changed, so the
ControlCommandsSnapshot canary does not move. The bound is only reachable through
`clip.link_create`'s `clips` argument — `readClipList`'s one caller — and a list a real group holds
(64 ids are asserted in the test) still reads.

## Test matrix (regression target confirmed first)

Existing target: `tests/src/core/ClipLinkTest.cpp` (ctest name `ClipLinkTest`,
`tests/CMakeLists.txt:204`, already registered in `tests/all-sources.txt:7306` and
`tests/upstream-modifications.txt:10343`).

| Path | Case | Test |
|---|---|---|
| normal | a unique list of 64 ids is still read, in order | new `aClipListPastTheBoundIsRefusedBeforeAnyIdIsRead`; existing `aRefusedClipListWritesNothingIntoTheCallersVector` (order) |
| failure | a list over the bound is refused `InvalidArgs` and writes nothing | new `aClipListPastTheBoundIsRefusedBeforeAnyIdIsRead` |
| failure | duplicate / non-string / empty / missing `clips` keep their typed refusals | existing `aRefusedClipListWritesNothingIntoTheCallersVector` (passes unchanged) |
| exhaustion | 8192 unique ids — the shape that amplified, refused before any id is read | new slot above |
| reconfiguration | n/a: the reader is stateless (header comment: inline, no state, no registry); no engine or song state to reconfigure | — |
| audio thread | not reachable: the only caller is the control handler at `ControlCommandsClipLink.cpp:217`; nothing was added to a render path, and nothing here allocates on the audio thread | grep of `readClipList` callers |
| supported platforms | header-only `QSet`/`QString`/`QJsonArray`, no Qt-6-only API; built and run here on linux-x86_64 / Qt 6.12.0 (zene + 6 test binaries) | build-2 / build-4 logs |

The second new slot, `theClipListDedupeUsesSetMembership`, pins the *algorithmic* contract: equal
cost for the first and the last id. Its result is identical for a scan and a set, and timing it is
flaky, so it asserts the reader's shape as text — the same deterministic device
`tests/src/core/RevisionTimelineTestParts1.h:204-220` uses for its own comparison-tag union. No
clock, no sleep, no thread.

## Commands and exit codes (all logs in `~/.config/kads/zene/state/runs/new-p16-346.r1/logs`)

RED — test added, product fix not yet applied (`build-1.log`, `test-1-red.log`):

```
cmake --build build --target ClipLinkTest -j4                     # EXIT=0
cd build/tests && ctest -R ClipLinkTest --output-on-failure      # EXIT=8
FAIL!  : ClipLinkTest::aClipListPastTheBoundIsRefusedBeforeAnyIdIsRead() '!control::cliplink::readClipList(...uniqueClipIds(8192)...)' returned FALSE. (a 'clips' list of 8192 unique ids was accepted: the reader has no size bound)
FAIL!  : ClipLinkTest::theClipListDedupeUsesSetMembership() 'body.contains(QStringLiteral("QSet<QString>"))' returned FALSE. (the duplicate check holds the ids in a sequence, not a set)
```

GREEN — fix applied, every target that includes the header rebuilt (`build-2.log`,
`test-2-green.log`, `test-3-slots-green.log`):

```
cmake --build build --target zene ClipLinkTest ClipLinkPersistenceTest ClipOffsetFadeTest ClipOffsetFadePairTest LinkedClipGroupEditsTest LinkedClipEditsTest -j4   # EXIT=0
cd build/tests && ctest -R "ClipLinkTest|ClipLinkPersistenceTest|ClipOffsetFadeTest|ClipOffsetFadePairTest|LinkedClipGroupEditsTest|LinkedClipEditsTest" --output-on-failure   # EXIT=0 (6/6 passed)
cd build/tests && ./ClipLinkTest aClipListPastTheBoundIsRefusedBeforeAnyIdIsRead theClipListDedupeUsesSetMembership   # EXIT=0 (4 passed, 0 failed, 0 skipped)
```

Step 4b — the test catches the bug (`build-3-reversed.log`, `test-4-red-reversed.log`,
`build-4-restored.log`, `test-5-green-restored.log`, `test-6-family-green.log`):

```
git diff -- include/ControlClipLinkSupport.h > LOGS/fix.patch                  # DIFF_EXIT=0 (72 lines)
git apply -R LOGS/fix.patch                                                    # APPLY_R_EXIT=0
cmake --build build --target ClipLinkTest -j4                                   # BUILD_EXIT=0
cd build/tests && ./ClipLinkTest aClipListPastTheBoundIsRefusedBeforeAnyIdIsRead theClipListDedupeUsesSetMembership   # TEST_EXIT=2 (FAIL: both assertions above, same messages)
git apply LOGS/fix.patch                                                       # APPLY_EXIT=0
cmake --build build --target zene ClipLinkTest ClipLinkPersistenceTest ClipOffsetFadeTest ClipOffsetFadePairTest LinkedClipGroupEditsTest LinkedClipEditsTest -j4   # BUILD_EXIT=0
cd build/tests && ./ClipLinkTest aClipListPastTheBoundIsRefusedBeforeAnyIdIsRead theClipListDedupeUsesSetMembership   # TEST_EXIT=0
cd build/tests && ctest -R "ClipLinkTest|ClipLinkPersistenceTest|ClipOffsetFadeTest|ClipOffsetFadePairTest|LinkedClipGroupEditsTest|LinkedClipEditsTest" --output-on-failure   # EXIT=0 (6/6)
```

Gates (`gate-1.log`, `FEATURE_CHECK_LOG_DIR=LOGS/gates`):

```
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>   # EXIT=0
  PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace / no-tautology / doc-figures
  PASS  complexity      no new item in your files
  PASS  file-length     no new item in your files
RESULT: PASS
```

Registration: no new file, so no source list gained an entry. `include/ControlClipLinkSupport.h` is
already fork-NEW (`tests/fork-sources.txt:1142`, `tests/all-sources.txt:4690`); the changed test file
got this cluster's reason appended to its existing `tests/upstream-modifications.txt` entry
(`:6415`). Both are in this commit.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Yes: reversed `TEST_EXIT=2` with both assertions failing on the reported behaviour
  (`test-4-red-reversed.log`), restored `TEST_EXIT=0` (`test-5-green-restored.log`); both builds
  `BUILD_EXIT=0`, so the reverted run reaches assertions rather than a compile error.
- **Deterministic: no wall-clock timing, sleeps or races.** The cap case uses fixed injected list
  sizes (8192 / 64 ids) and a plain function call; the shape case reads the header text from the
  built tree (`QCoreApplication::applicationDirPath()`), no clock and no concurrency. No test seam was
  needed, so none was added.
- **At the cause and complete: every caller and sibling checked.** `readClipList` has exactly one
  caller, `src/core/ControlCommandsClipLink.cpp:217`, which reads the list before resolving ids and
  needs no change. Siblings: `note.across` already dedupes with `QSet<QString>` and caps at
  `MaxClips = 64` on the deduplicated list (`src/core/ControlCommandsNoteAcross.cpp:64`, `:80-88`) —
  consistent, untouched. `device.copy`'s `destinations()` (`src/core/ControlCommandsDeviceCopy.cpp:100-104`)
  has the same `QStringList::contains` shape but is a different command family, so it is a follow-up
  below, not a change here.
- **No collateral damage.** Argument reading only: no serialized field, no save format, no command id,
  schema or description changed, so old projects load and save exactly as before and the snapshot
  canary does not move. The new bound cannot reject a real caller: 64 ids still read (asserted), and
  4096 is far past the largest group a project is worked in; a link group is what one undo step must
  cover. The existing refusals (empty, non-string, duplicate) keep their messages and the
  "leaves `out` untouched" contract — that test passes unchanged.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is REAL/FIXED, and the
  pre-fix code is quoted above (`git show 8e48d6bd35:include/ControlClipLinkSupport.h`, `:190` and `:201`).

## Other findings

- `src/core/ControlCommandsDeviceCopy.cpp:100-104`: `destinations()` dedupes the `to` list with
  `QStringList::contains` and no size bound — the same request-driven quadratic shape as this bug
  (a 1 MiB request line still carries thousands of channel destinations). Different command family;
  out of this unit's scope, worth its own fix + regression.
- Beyond the reader, `clip.link_create` resolves each id with `resolveClip`
  (`src/core/ControlEditSupport.cpp:166`), which rebuilds `enumerateClips()` per call, and
  `clipIdOf` (`include/ControlClipLinkSupport.h:94`) scans it per call. A bulk link of k ids into an
  m-clip song is therefore O(k·m) after the list is read. That is bounded by the project's own clip
  count (each id must name a live clip), not by the request size, and every id-resolving control
  command shares the shape; not changed here.
