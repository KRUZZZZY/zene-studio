FIXED
# cluster new-p14-347 — invalid `visible` text hides a track

**Verdict: FIXED.** A `<track>` element whose `visible` attribute is not a number used to
load as a HIDDEN track (`toInt()` answers 0 for text it cannot parse, and 0 is this
vocabulary's "hidden"). It now takes the default `TRACK_RESTORE_SCHEMA` declares
("absent => visible"), and the three sibling attributes of the same table
(`folder`, `autolanes`, `mixlink`) are read through the same checked helper so the
family cannot drift. The regression fails on the original code and passes with the fix.

## Evidence (file:line, current tree)

- **The bug.** `src/core/Track.cpp:1055` (before the fix, historical `~923`):
  `m_visible = element.attribute( "visible", trackRestoreDefault( "visible" ) ).toInt() != 0;`
  — the default only applied when the attribute was ABSENT; present-but-unreadable text
  went through an unchecked `toInt()` and became `false`.
- **The contract it broke.** `src/core/Track.cpp:95-100` — `TRACK_RESTORE_SCHEMA` states
  the rule once: `{ "visible", "1" },  // absent => visible`, and the table's own comment
  (`src/core/Track.cpp:73-80`) says reset-on-absence is derived from it because a
  checkpoint restore re-loads the element. `include/Track.h:628-631` states the same for
  `m_visible`: "true unless the file says otherwise". Text that is not a number says
  nothing — it must not be read as the one value that HIDES.
- **Why 0 is not a harmless fallback.** The only value this build ever writes is
  `visible="0"` for a hidden track (`src/core/Track.cpp:734-736`), so 0 is exactly
  "hidden"; a corrupted/hand-edited value therefore asserted a state the file never
  stated.
- **Precedent, same rule in the same feature area.** `src/core/TrackContainerFolders.cpp:166-172`
  (`loadVisibilitySetState`) validates each `tracks="..."` token with `toInt(&parsed)` and
  drops the unparseable ones with the comment "An unparseable token must NOT join the set
  as 0 - 0 is a valid track ID". `src/core/Track.cpp:871-877` (`monitor`) already reads
  its attribute with the checked pattern and falls back to `defaultMonitorMode()`.
- **The fix.** New file-local helper `trackRestoreInt()` (`src/core/Track.cpp:122-140`):
  reads the attribute with the schema default, `toInt(&parsed)`, and returns the default
  when the text does not parse. The schema's four attribute reads now use it:
  `folder` (`:1054`), `visible` (`:1055`), `autolanes` (`:1061`), `mixlink` (`:1069-1070`).
  No header change; no other file changed for the fix.
- **Regression test.** `tests/src/core/TrackFolderTest.cpp:1589`
  `unreadableAttributeTextTakesTheDeclaredDefault()`, with the file fixture
  `projectWithUnreadableTrackAttributes()` (`:133`) and the lookup helper `trackNamed()`
  (`:1682`). It writes a current-version project carrying three tracks — no `visible`,
  `visible="0"`, and `visible="bad" autolanes="1" mixlink="bad"` — loads it through the
  real `Song::loadProject`, and requires: default track visible, hidden track hidden,
  unreadable track VISIBLE, the numeric `autolanes` still folded, and `mixlink="bad"` not
  adopted as channel 0. It then re-saves through `Song::saveProjectFile` and requires
  exactly one `visible="0"` and no `mixlink` in the bytes.

## Test matrix (step 3)

| Path | Case | Where |
|---|---|---|
| normal | absent `visible` ⇒ visible; `visible="0"` ⇒ hidden | new slot; `everyFolderFieldResetsOnAbsence` (`:294`), `legacyProjectGrowsNoFolderState` (`:465`) |
| normal sibling | numeric `autolanes="1"` ⇒ folded | new slot |
| failure (the bug) | `visible="bad"` ⇒ visible default, not hidden | new slot (fails pre-fix) |
| failure sibling | `mixlink="bad"` ⇒ no link, not channel 0 | new slot (fails pre-fix) |
| exhaustion | not applicable: this path has no allocation, count or size bound; `toInt(&ok)` reports overflow as failure through the same branch (not separately cased) | — |
| reconfiguration | after a load the re-save states the loaded state (one `visible="0"`, no adopted `mixlink`) | new slot |
| audio thread | none: only `Track::loadTrack` (control thread, project/preset load) changed; no render/process/play code touched, nothing added allocates/locks/waits/logs there | `src/core/Track.cpp:1054-1070` |
| platforms | `QString::fromLatin1`, `QString::toInt(bool*)`, `QString::count`, `QDomElement::attribute` — all Qt 5.15 and Qt 6; no POSIX path, no `windows.h` name, no Qt-6-only API | helper + test |

## Commands and EXIT codes

Run from the worktree root unless a `cd` is shown. `LOGS` =
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-347.r1/logs`.

| Step | Exact command | Exit | Log / result |
|---|---|---:|---|
| RED build (test only, original code) | `cmake --build build --target TrackFolderTest -j4 > LOGS/build-1-red.log 2>&1` | 0 | build-1-red.log |
| **RED** test | `cd build/tests && ctest -R TrackFolderTest --output-on-failure > LOGS/test-1-red.log 2>&1` | **8** | `FAIL! : TrackFolderTest::unreadableAttributeTextTakesTheDeclaredDefault() 'unreadable->isVisible()' returned FALSE. (visible="bad" is not the value 0: it takes the declared default (visible))`; `Totals: 43 passed, 1 failed`; 0 of 1 family tests passed |
| GREEN build (with fix) | `cmake --build build --target TrackFolderTest -j4 > LOGS/build-2-green.log 2>&1` | 0 | build-2-green.log |
| **GREEN** test | `cd build/tests && ctest -R TrackFolderTest --output-on-failure > LOGS/test-2-green.log 2>&1` | **0** | `100% tests passed out of 1` |
| 4b: save product diff | `git diff -- src/core/Track.cpp > LOGS/fix.patch` | 0 | fix.patch |
| 4b: reverse fix | `git apply -R LOGS/fix.patch` | 0 | |
| 4b: rebuild without fix | `cmake --build build --target TrackFolderTest -j4 > LOGS/build-3-reverse.log 2>&1` | 0 | build-3-reverse.log |
| 4b: **must FAIL** without fix | `cd build/tests && ctest -R TrackFolderTest --output-on-failure > LOGS/test-3-reverse.log 2>&1` | **8** | same assertion; `Totals: 43 passed, 1 failed` |
| 4b: re-apply fix | `git apply LOGS/fix.patch` | 0 | |
| 4b: rebuild with fix | `cmake --build build --target TrackFolderTest -j4 > LOGS/build-4-reapply.log 2>&1` | 0 | build-4-reapply.log |
| 4b: **must PASS** with fix | `cd build/tests && ctest -R TrackFolderTest --output-on-failure -V > LOGS/test-4-reapply.log 2>&1` | **0** | `PASS : TrackFolderTest::unreadableAttributeTextTakesTheDeclaredDefault()`; `Totals: 44 passed, 0 failed, 0 skipped` |
| sibling suites build | `cmake --build build --target AutomationLaneChildrenTest AutomationLaneChildGuiTest TrackAddRoutingTest -j4 > LOGS/build-5-siblings.log 2>&1` | 0 | build-5-siblings.log |
| sibling suites run | `cd build/tests && ctest -R "TrackFolderTest\|AutomationLaneChildrenTest\|AutomationLaneChildGuiTest\|TrackAddRoutingTest" --output-on-failure > LOGS/test-5-siblings.log 2>&1` | **0** | `100% tests passed out of 4` |
| product build | `cmake --build build --target zene -j4 > LOGS/build-6-zene.log 2>&1` | 0 | build-6-zene.log |
| gates (before the list entry) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOGS/gates-1.log 2>&1` | **0** | `RESULT: PASS`, 8 rows PASS |
| gates (final, after the list entry) | same command `> LOGS/gates-2.log 2>&1` | **0** | `RESULT: PASS`, 8 rows PASS |

Gate table (gates-2.log):

```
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

## Files committed

- `src/core/Track.cpp` (the fix: `trackRestoreInt()` + four read sites + the comment)
- `tests/src/core/TrackFolderTest.cpp` (fixture, slot, `trackNamed()`)
- `tests/upstream-modifications.txt` (declared divergence for the inherited `src/core/Track.cpp`)
- `docs/qwen-fixes-2026-10/cluster-new-p14-347.md` (this report)

No header changed (the helper is file-local in an anonymous namespace), so no other target
needed a rebuild for a declaration. `TrackFolderTest.cpp` was already registered in
`tests/CMakeLists.txt:1324`. No control command was added, so the ControlCommandsSnapshot
canary is untouched.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.**
   RED `test-1-red.log`, EXIT 8 (`'unreadable->isVisible()' returned FALSE`, 43 passed /
   1 failed). GREEN `test-2-green.log`, EXIT 0. Patch toggle (4b): `git diff` (EXIT 0),
   `git apply -R` (EXIT 0), rebuild (EXIT 0), `test-3-reverse.log` **EXIT 8**;
   `git apply` (EXIT 0), rebuild (EXIT 0), `test-4-reapply.log` **EXIT 0** with
   `PASS : ...unreadableAttributeTextTakesTheDeclaredDefault()` and `Totals: 44 passed`.
2. **The test is deterministic.** No wall-clock, sleep, timer or thread. Its inputs are a
   literal project file written into a `QTemporaryDir`, loaded through
   `Song::loadProject`, the loaded model (`isVisible()`, `linkedChannelId()`,
   `automationLanesCollapsed()`), and one `saveProjectFile` whose bytes are read back.
   The version string comes from the existing `projectVersion()` helper (a fresh
   `DataFile`), not from the test's own output.
3. **The fix is at the cause and complete.**
   - The cause is one read: the schema's attribute is converted unchecked, and 0 is a
     meaningful value in this vocabulary. All four attributes the same table governs are
     now read through `trackRestoreInt()` (`folder`, `visible`, `autolanes`, `mixlink`).
     Their valid (numeric) reads are unchanged.
   - Both paths into `loadTrack()` were checked: the project load (`loadSettings` →
     `loadTrack(element, false)`, `src/core/Track.cpp:1107`) and the preset load
     (`loadPreset` → `loadTrack(element, true)`, `:1089`). A preset carries none of these
     attributes, and `mixlink` keeps its `ProjectIds::isDocumentElement` guard (`:1067-1070`).
   - No other reader of `visible` TEXT exists (`grep` over `src/` finds only
     `src/core/Track.cpp:1055`); the writer emits only `0` (`:734-736`). The value flows
     into `bool m_visible` → `isVisible()` / `setVisible()` and the visibility-set
     commands, all unchanged.
   - The sibling reads LEFT ALONE, each with a reason: `type` (`:856-860`) only warns on a
     mismatch (deliberately, see `docs/qwen-fixes-2026-10/cluster-new-p12-287-port.md`);
     `trackheight` (`:1029-1032`) invalid → 0 is below `MINIMAL_TRACK_HEIGHT`, so the
     previous height stays; `mutedBeforeSolo` (`:869`) uses `QVariant::toBool()`, where
     invalid is `false` = the default; `monitor` (`:871-877`) already used the checked
     pattern.
4. **No collateral damage.** A file this build writes carries only `visible="0"` (or no
   attribute), and every integer parses exactly as before, so old projects and saved data
   load as before; `legacyProjectGrowsNoFolderState`, `everyFolderFieldResetsOnAbsence`,
   `visibilitySetsSurviveASaveAndReopen` and the malformed-binding slots all pass in
   `test-4-reapply.log`. The sibling suites that exercise the other three attributes pass
   (`test-5-siblings.log`, 4 of 4). No new limit or check exists to reject a legitimate
   caller: the helper only changes values that do not parse, and each such change moves
   the value to the schema's own default (-1 folder / -1 link / 0 fold / visible), which
   is what an absent attribute already yields. The scope of that change covers overflow
   text ("999999999999") too: it reaches the same `toInt(&ok)` failure branch and takes the
   declared default; it is not separately cased, and nothing in this build writes such a
   value.
5. **Verdict is FIXED, not ALREADY-FIXED / FALSE-POSITIVE**, so no claim-only proof is
   needed; the REAL verdict rests on `src/core/Track.cpp:1055` (the unchecked read), the
   contract at `:95-100` and `include/Track.h:628-631`, and the write side at `:734-736`.
   The pre-fix run (`test-1-red.log`) shows the hidden state it produced.

## Other findings

None fixed here. Noticed while reading `loadTrack()`: `folder` and `mixlink` had the same
unchecked read as `visible`; both are corrected by this change (covered by the mixlink
assertion in the new slot). The `type` comparison at `src/core/Track.cpp:856` still
converts unchecked but only warns, as documented in cluster-new-p12-287-port.
