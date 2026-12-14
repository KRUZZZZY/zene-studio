FIXED

Cluster 5290: Tags inside comments or CDATA can be counted as elements.

## Verdict evidence

REAL, confirmed in this session before any edit:

- `src/core/RevisionTimelineCompare.cpp:69-73` (pre-fix): `indexPastTagEnd`
  returned `text.indexOf('>', open) + 1`, i.e. stopped at the first `>`.
- `src/core/RevisionTimelineCompare.cpp:84-89` (pre-fix): `countOneConstruct`
  lumped close tags, processing instructions and declarations together
  (`first == '/' || first == '?' || first == '!'`) and returned
  `indexPastTagEnd(text, nameStart)`, with no special case for `<!--` or
  `<![CDATA[`.
- `src/core/RevisionTimelineCompare.cpp:99-109` (pre-fix): `elementCounts`
  resumed scanning at that returned index, so a `<note>` after an early `>`
  inside a comment/CDATA section was counted by the element branch.
- Real trigger in a shipped fixture: `tests/emptyproject.mmp:271` has
  `<projectnotes ...><![CDATA[<!DOCTYPE HTML PUBLIC ...strict.dtd">` followed
  by `<html><head><meta ...><style ...><p ...><span ...>` on lines 272-275;
  the old scanner counted those phantom tags after the DOCTYPE `>`.

Sibling check: `elementCounts(leftText)` / `elementCounts(rightText)` at
`src/core/RevisionTimelineCompare.cpp:228-229` (pre-fix numbering) share the
one scanner, so the single fix covers both comparison sides. A search for
`indexPastTagEnd` / `isNameChar` found them only in this file, so no parallel
C++ tag scanner needed the same change. The sole external caller,
`revisions.compare` in `src/core/ControlCommandsRevisions.cpp`, passes both
byte streams to `compareRevisionDocuments`; its JSON shape is unchanged.

## Fix

`src/core/RevisionTimelineCompare.cpp:77-98`: added `indexPastDelimiter`
(index just past a given delimiter, or `text.size()` when unterminated) and
`indexPastCommentOrCdata` (`<!--` skips past `-->`; `<![CDATA[` skips past
`]]>`). `countOneConstruct` at lines 109-117 now consults that helper before
falling back to the generic first-`>` skip for close tags, PIs and other
declarations. Unterminated comments/CDATA degrade to end-of-text, preserving
the documented hand-edited-file tolerance at lines 9-12 of the same file.
Scope is deliberately the two constructs named in the finding; other `!`
declarations (e.g. DOCTYPE internal subsets) and `<?...?>` PIs keep their
existing first-`>` behaviour.

Consequence, intended: counts for real projects containing project-notes
CDATA (such as `tests/emptyproject.mmp:271`) drop the phantom
html/head/meta/style/p/span tags.

## Regression test

New slot `tagsInsideCommentsAndCdataAreNotCounted`, declared at
`tests/src/core/RevisionTimelineTest.cpp:220` and defined at
`tests/src/core/RevisionTimelineTestParts1.h:158`. It calls
`compareRevisionDocuments` on
`<?xml version="1.0"?><song><!-- a > <note> <bogus> --><![CDATA[x > <note> <bogus>]]><note/></song>`
versus the same document without the constructs: expects
`differing_tag_count == 0`, equal `a`/`b` element totals (2 each, so the real
`<note/>` after the constructs still counts) and `element_delta == 0`. It
also asserts unterminated comment and CDATA sections terminate the scan,
count only the elements before them, and report no differing tags. No
timing, sleeps or races are involved.

## Commands and EXIT codes

All build/test logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/5290.r1/logs/` (numbered files).

- RED (test added, no product fix):
  `cmake --build build --target RevisionTimelineTest -j4 > .../logs/build-1.log 2>&1` EXIT=0
  `ctest -R RevisionTimelineTest --output-on-failure > .../logs/test-1-red.log 2>&1` (from `build/tests`) EXIT=8
  Failure seen: `FAIL! RevisionTimelineTest::tagsInsideCommentsAndCdataAreNotCounted()`
  `Actual (differing_tag_count): 2 Expected (0)` at
  `tests/src/core/RevisionTimelineTestParts1.h(168)`; 36 passed, 1 failed.
- GREEN (with fix):
  `cmake --build build --target RevisionTimelineTest -j4 > .../logs/build-2.log 2>&1` EXIT=0
  `ctest -R RevisionTimelineTest --output-on-failure > .../logs/test-2-green.log 2>&1` EXIT=0
  `cmake --build build --target zene -j4 > .../logs/build-3-zene.log 2>&1` EXIT=0
- 4b proof (test catches the bug):
  `git diff -- src/core/RevisionTimelineCompare.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` EXIT=0
  `cmake --build build --target RevisionTimelineTest -j4 > .../logs/build-4-reverted.log 2>&1` EXIT=0
  `ctest -R RevisionTimelineTest --output-on-failure > .../logs/test-4b-red.log 2>&1` EXIT=8
  (36 passed, 1 failed: the new slot)
  `git apply .../logs/fix.patch` EXIT=0
  `cmake --build build --target RevisionTimelineTest -j4 > .../logs/build-5-reapplied.log 2>&1` EXIT=0
  `ctest -R RevisionTimelineTest --output-on-failure > .../logs/test-5-green.log 2>&1` EXIT=0
  `cmake --build build --target zene -j4 > .../logs/build-6-zene-final.log 2>&1` EXIT=0
- Gates:
  `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-5290 > .../logs/feature-check-1.log 2>&1` EXIT=0
  Table: PASS fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures, complexity, file-length;
  `RESULT: PASS`.

## Self-check

- REAL with evidence: yes, cited above from this session's read of
  `src/core/RevisionTimelineCompare.cpp` (pre-fix lines 69-73, 84-89,
  99-109) and `tests/emptyproject.mmp:271-275`.
- Regression test fails without the fix and passes with it: yes, RED
  EXIT=8 with `differing_tag_count` actual 2 vs expected 0
  (`logs/test-1-red.log`), GREEN EXIT=0 (`logs/test-2-green.log`), and the
  4b revert/re-apply cycle reproduced both outcomes (`logs/test-4b-red.log`
  EXIT=8, `logs/test-5-green.log` EXIT=0).
- Deterministic, no timing/sleeps/races: yes, direct
  `compareRevisionDocuments` calls on fixed byte strings.
- Fix at the cause, siblings consistent: yes, the one shared scanner feeds
  both comparison sides; `indexPastTagEnd`/`isNameChar` occur only in this
  file; no new control command and no JSON shape change.
- No collateral damage: old projects load exactly as before (read-only
  counting only); behaviour changes only for tags quoted inside comments /
  CDATA preceded by `>`, which is the bug. No new file, so no
  `tests/fork-sources.txt` / `tests/upstream-modifications.txt` entry is
  needed (`src/core/RevisionTimelineCompare.cpp` is already listed in
  `tests/fork-sources.txt`), and feature_check PASSes fork-sources.
- Realtime/undo/commands: nothing on the audio thread; no allocation, lock,
  wait or logging added to any realtime path; undo untouched; no control
  command added.
- Registration and gates: `feature_check.py` EXIT=0, all PASS (see above).
  New helpers keep the branchy delimiter logic out of `countOneConstruct`
  (CCN budget note at lines 100-103); complexity gate PASSes.
- ASK: regression test fails reverted / passes with fix (exit codes): RED
  (reverted, also the initial pre-fix run) ctest EXIT=8 with
  `differing_tag_count` actual 2 vs expected 0; GREEN ctest EXIT=0.
  Evidence: `logs/test-1-red.log`, `logs/test-4b-red.log`,
  `logs/test-2-green.log`, `logs/test-5-green.log`.
- ASK: deterministic, no timing/sleeps/races (seam / injected values): yes.
  No seam is needed because `compareRevisionDocuments` is a pure function of
  its two `QByteArray` arguments; the test injects fixed byte strings only
  and asserts on the returned JSON counts.
- ASK: fix at the cause, every caller/sibling checked: yes. The sole
  scanner invocation sites are `elementCounts(leftText)` and
  `elementCounts(rightText)` in `compareRevisionDocuments`
  (`src/core/RevisionTimelineCompare.cpp:255-256` post-fix); both sides use
  the one fixed scanner. `indexPastTagEnd`/`isNameChar` occur only in this
  file, and the external `revisions.compare` caller keeps its JSON shape.
- ASK: no collateral damage / limits: yes. No limit or check was added;
  counting is read-only, saved data and loading are untouched, and the only
  behaviour change is not counting tags inside comments/CDATA.
- ASK: ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable. The verdict
  is FIXED (REAL bug), evidenced by the pre-fix code cited above and the
  RED run (`differing_tag_count` 2 vs 0) before the fix.

## Other findings

None.
