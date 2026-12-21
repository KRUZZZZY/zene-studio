FIXED

# Cluster new-p10-325 — Provenance byte accounting mismeasures supplementary Unicode characters

## Verdict and root cause

REAL, fixed. The pre-fix counter in `src/core/ProvenanceSection.cpp`
(`escapedCharBytes`, formerly lines 128-135, called per code unit by
`escapedAttributeBytes`) measured each UTF-16 code unit in isolation:
`QString(character).toUtf8().size()`. For a supplementary character the two
surrogate halves were measured separately, and a lone surrogate half's own
`toUtf8()` is empty on this Qt (6.12.0), so every supplementary character was
undercounted by 4 bytes (0 counted vs the 4-byte UTF-8 sequence the writer
emits). `Change.bytes` therefore understated the serialised entry, so the byte
cap in `trim()` could be exceeded by loaded history carrying supplementary
characters in an attribute (only the loaded path can carry them; freshly
recorded fields are ASCII digests/ids).

Two scout claims did not survive verification and are corrected here:

- Direction: the scout predicted an overcount (+2 per character, replacement
  encoding). Measured on this Qt the sign is opposite: undercount by 4 per
  supplementary character. Probe evidence (log `probe-run.log`, EXIT=0):
  `half U+d83d single utf8size=0`, `half U+de00 single utf8size=0`, whole
  emoji `utf8size=4 (f09f9880)`.
- Escape rule: the scout said to keep "5 bytes for each of & < > \" '". That
  rule (the old code comment) does not match the writer. QDom's `encodeText`
  in qtbase `src/xml/dom/qdom.cpp` — fetched for both 5.15 and 6.8, identical
  mapping — escapes `&`→`&amp;` (5), `<`→`&lt;` (4), `"`→`&quot;` (6), `>`→
  `&gt;` (4) only after `]]` (raw otherwise), leaves `'` raw, and with
  attribute-value normalisation on rewrites tab/CR/LF as `&#x9;`/`&#xd;`/
  `&#xa;` (5 each). The same mapping was observed through the real save path
  by the regression test's RED diff arithmetic (below). Fixing only the
  surrogate half would have left the counter unequal to the serialised bytes
  for `<`, `"`, `>`, `'`, and tab, so the fix follows the finding's own
  instruction: count from the complete string "applying the same escaping
  rules as the XML writer".

## Fix

`src/core/ProvenanceSection.cpp:125-163`: `escapedAttributeBytes` now takes
`value.toUtf8().size()` over the whole string (a surrogate pair is one 4-byte
UTF-8 sequence) and adds, per character, only the expansion QDom applies
beyond the raw 1-byte ASCII width (`attributeEscapeExtraBytes`,
`src/core/ProvenanceSection.cpp:134-142`). `serialisedBytes`
(`src/core/ProvenanceSection.cpp:177`) and all its callers — `append`
(:289), `updateLastAfter` (:302), `load` (:374) — share this one counter, and
the writer it must equal is `writeTo`'s `setAttribute` block (:456-464), so
one fix covers every path. No header change.

Siblings checked and left untouched, already whole-string measurements:
`control::serialisedRecordBytes` in `src/core/ControlTransactions.cpp` and
`ProjectJournal::serialisedBytes` in `src/core/ProjectJournalBounds.cpp:60-63`.
A tree search for other per-`QChar` `toUtf8()` measurements in this role found
none.

## Regression test

`tests/src/core/ProvenanceSectionTest.cpp:528`
(`countedBytesMeasureSupplementaryCharactersAsOneUtf8Sequence`), next to the
existing byte-measurement slot at :482. It writes a crafted project whose
`<z:change>` command attribute contains two U+1F600 supplementary characters
plus `& < > " '`, a `]]>` sequence and a tab, loads it through the real loader,
saves, and compares the loaded `Change.bytes` against the saved entry's own
UTF-8 size sliced from the file bytes. The existing ASCII measurement slot
(:482) still passes unchanged in the same run.

RED on the original code (final test version): `Actual (held.at(0).bytes):
137`, `Expected (serialisedEntry.toUtf8().size()): 140` — net −3, exactly the
sum of the per-character discrepancies (supplementary −8, `<` +1, plain `>` +4,
`"` −1, `'` +4, `]]>`'s `>` +1, tab −4), which independently confirms every
writer mapping above through the application's own save path.

## Commands and EXIT codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-325.r1/logs`.
CTest commands ran from `build/tests`; builds from the worktree root. Every
command was run unpiped with output redirected to a new numbered log file.

| Step | Exact command | EXIT |
| --- | --- | --- |
| RED build (first version of test) | `cmake --build build --target ProvenanceSectionTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` | 0 |
| RED run (first version) | `ctest -R ProvenanceSectionTest --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?` | 8 (actual 109 vs expected 117: −4 per supplementary character) |
| RED build (expanded test) | `cmake --build build --target ProvenanceSectionTest -j4 > .../logs/build-3.log 2>&1; echo EXIT=$?` | 0 |
| RED run (expanded test) | `ctest -R ProvenanceSectionTest --output-on-failure > .../logs/test-3.log 2>&1; echo EXIT=$?` | 8 (actual 137 vs expected 140) |
| GREEN build | `cmake --build build --target ProvenanceSectionTest -j4 > .../logs/build-4.log 2>&1; echo EXIT=$?` | 0 |
| GREEN run | `ctest -R ProvenanceSectionTest --output-on-failure > .../logs/test-4.log 2>&1; echo EXIT=$?` | 0 (15/15 slots pass) |
| 4b: save product patch, revert it | `git diff -- src/core/ProvenanceSection.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch; echo EXIT=$?` | 0 |
| 4b: rebuild without fix | `cmake --build build --target ProvenanceSectionTest -j4 > .../logs/build-8.log 2>&1; echo EXIT=$?` | 0 |
| 4b: run without fix (final test version) | `ctest -R ProvenanceSectionTest --output-on-failure > .../logs/test-7.log 2>&1; echo EXIT=$?` | 8 (14 passed, 1 failed — the new slot) |
| 4b: re-apply product patch | `git apply .../logs/fix.patch; echo EXIT=$?` | 0 |
| 4b: rebuild with fix | `cmake --build build --target ProvenanceSectionTest -j4 > .../logs/build-9.log 2>&1; echo EXIT=$?` | 0 |
| 4b: run with fix (final) | `ctest -R ProvenanceSectionTest --output-on-failure > .../logs/test-8.log 2>&1; echo EXIT=$?` | 0 (1/1 test target passed) |
| Full binary rebuild | `cmake --build build --target zene -j4 > .../logs/build-10.log 2>&1; echo EXIT=$?` | 0 |
| Feature gate, first run | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/feature-check-1.log 2>&1; echo EXIT=$?` | 1 (file-length: test file 502 code lines over the 500 limit) |
| Feature gate, after compacting the new test's wrapped lines (no logic change; gate not re-anchored) | same command, `.../logs/feature-check-2.log` | 0 (all 8 gates PASS) |
| Completion check, pre-commit | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p10-325 > .../logs/submit-check-1.log 2>&1; echo EXIT=$?` | 1 (expected: report/commit missing at that point; ASK items answered below) |

The probe used to establish the surrogate and escaping behaviour was compiled
and run this session (`probe-build.log`, EXIT=0; `probe-run.log`, EXIT=0); its
scratch directory was deleted afterwards.

## Self-check

- **Regression test fails without the fix and passes with it (exit codes).**
  With the product patch reverted (`git apply -R`, EXIT=0): build EXIT=0,
  `ctest -R ProvenanceSectionTest` EXIT=8, failing exactly at
  `countedBytesMeasureSupplementaryCharactersAsOneUtf8Sequence`
  (`test-7.log`). With the patch re-applied (`git apply`, EXIT=0): build
  EXIT=0, same ctest EXIT=0, 15/15 slots pass (`test-8.log`).
- **Deterministic: no wall-clock timing, sleeps or races.**
  The test injects fixed values only: a hand-written `<z:provenance>` with
  fixed `at="2026-01-01T00:00:00Z"` and `instance="0123abcd-456"`, loaded
  through `Song::loadProject` and saved through `saveProjectFile`. The
  assertion compares two byte counts of the same entry (in-memory counter vs
  the saved file slice); no clock, sleep, thread, or ordering assumption is
  involved.
- **Fix at the cause and complete; every caller and sibling checked.**
  The single counter `escapedAttributeBytes` feeds `serialisedBytes`, whose
  callers are `append` (`ProvenanceSection.cpp:289`), `updateLastAfter`
  (:302) and `load` (:374) — all covered by the one change. The writer it
  mirrors is `writeTo` (`:456-464`). Siblings `control::serialisedRecordBytes`
  (`ControlTransactions.cpp`) and `ProjectJournal::serialisedBytes`
  (`ProjectJournalBounds.cpp:60-63`) already measure whole serialisations and
  were verified and left untouched. The escape-set correction (beyond the
  supplementary-character headline) is in the same function, against the same
  contract ("counted bytes are the serialised bytes"), and is pinned by the
  same test; the scout's 5-byte rule and +2 overcount prediction are shown
  wrong by the probe and RED arithmetic above.
- **No collateral damage.** `Change.bytes` is an in-memory measurement
  excluded from `operator==` (`include/ProvenanceSection.h:69-76`) and never
  serialised, so saved projects load and re-save byte-identically — the
  family's round-trip and append-only slots all pass unchanged. No limit or
  check was added; nothing that legitimately exceeded a bound is newly
  rejected. Freshly recorded entries (ASCII digests/ids) measure exactly as
  before, as the unchanged slot at :482 confirms.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: verdict is
  FIXED, proven by the RED/GREEN pair above.
- **Realtime / undo / commands.** Provenance is UI-thread only
  (`include/ProvenanceSection.h:95-97`); nothing here runs on the audio
  thread, and the change adds no allocation, lock, log, or control command —
  it replaces per-code-unit allocations with one whole-string `toUtf8()` per
  attribute on the existing load/append measurement path. Undo behaviour is
  untouched.

## Files committed

- `src/core/ProvenanceSection.cpp`
- `tests/src/core/ProvenanceSectionTest.cpp`
- `docs/qwen-fixes-2026-10/cluster-new-p10-325.md`

Both source files were already registered (`feature_check.py` fork-sources
and all-sources gates PASS); no new product file was created, and no gate or
baseline was changed — the file-length gate was met by compacting the new
test's formatting, not by re-anchoring.

## Other findings

- The old code comment claimed QDom escapes five entities at five bytes each;
  in fact the entity lengths differ and `>`/`'` handling is conditional/raw
  (fixed here as part of the same counter contract, evidence above). No
  other instance of this pattern was found in the tree.
- Unverified locally: the Qt 5 writer path. The escape mapping was confirmed
  identical between qtbase 5.15 and 6.8 `qdom.cpp` `encodeText` by fetching
  both sources this session
  (`https://raw.githubusercontent.com/qt/qtbase/5.15/src/xml/dom/qdom.cpp`,
  `https://raw.githubusercontent.com/qt/qtbase/6.8/src/xml/dom/qdom.cpp`);
  only Qt 6.12.0 was executed here. A lone surrogate half inside an in-memory
  value cannot arise from the XML loader (valid UTF-8 input) or from freshly
  recorded ASCII fields, so no reachable value exercises that corner.
