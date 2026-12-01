FALSE-POSITIVE

# cluster gui-1201-session-import-a-dawproject-file-deflate-e7d694fc07a6 — "The fixture replaces an indistinguishable default session; agent mode hides its report"

## Verdict

FALSE-POSITIVE. Both halves of the finding describe behaviour the code and the
product contract intend, and the third thing the control asks for (a report that lists
what was damaged, and a refusal that names the problem) is implemented and was measured
end to end on this branch in the real binary this session:

1. **The fixture replaces an indistinguishable session.** `dawproject.import` is a
   whole-project REPLACE, not an append: `src/core/DawProjectSession.cpp:593-594`
   (`song->aboutToClearTracks(); song->clearAllTracks();`) then one track per model
   track at `:619`, and the command says so in its own description
   (`src/core/ControlCommandsDawProject.cpp:479`, "REPLACE the tracks, ..."). The
   sweep's fixture is an export of the *same* fresh session (`ux-sweep/gui.py:168`
   re-zips the export of the live session into `deflate-session.dawproject`), so the
   import puts back the four rows a fresh project already has. Measured: 4 tracks
   before, 4 tracks after, same names, `deviation_count: 0` (`probe-dawproject-4.log`).
2. **Agent mode logs the report instead of showing it.** The sweep's harness starts
   every instance with `--control-socket` (`tests/control_socket_harness.py:254-258`),
   which sets the agent flag, so `isUnattendedRun()` is true
   (`src/core/UnattendedRun.cpp:81-83`). The File menu's Import DAWproject item then
   takes the `qWarning` branch for a refusal (`src/gui/TrackRenderMenu.cpp:62-63`) and
   for the deviation notice (`:198-201`). That is the documented A13 contract
   (`include/UnattendedRun.h:43-51`: a modal in an unattended run is a wait on a click
   that never comes, measured as task #625).
3. **The report itself exists, is correct, and is shown to a human.** The notice text
   is one `- <detail>` line per deviation and empty for a clean container
   (`src/gui/TrackRenderMenu.cpp:175-192`), asserted by
   `tests/src/gui/TrackRenderMenuTest.cpp:99-108`; a refusal appends *every* deviation
   (`src/core/ControlCommandsDawProject.cpp:97-110`), asserted by
   `tests/src/core/DawProjectDeflateImportTest.cpp:498`; and the user-facing contract
   is written down at `docs/DAWPROJECT-INTERCHANGE.md:167` ("The File menu item
   **Import DAWproject...** shows the same list in a dialog after an import that
   proceeded"). With `isUnattendedRun()` false, both sites call
   `QMessageBox::warning` (`src/gui/TrackRenderMenu.cpp:63` and `:201`).

So the sweep observed a no-op-looking import and no dialog, which is what the design
produces for this fixture in this harness; it is not evidence of an import defect. The
log excerpt the sweep kept (`m0-train-58/results.jsonl:86`, `log_tail`) has no
`dawproject.import` line: the clean container produces none (nothing to report), and
the chunk recorded only that excerpt, not the app's stderr.

## What the control asks, and what the product does

| the control's sentence | the product | evidence |
|---|---|---|
| "Choose File > Import DAWproject... and select deflate-session.dawproject" | the item exists, names `dawproject.import`, opens a file dialog | `src/gui/TrackRenderMenu.cpp:206-216`; `tests/src/gui/TrackRenderMenuTest.cpp:92-97` |
| "The project imports and tracks appear" | it imports; the rows are the same four because the fixture is the same session | probe: `ok=True track_count=4`, tracks before/after identical |
| "If any entries were damaged or unsupported, a dialog lists each deviation on its own line" | the reply carries `deviations`, one line each in the notice; a clean container has none, so no dialog | probe: clean container `deviation_count=0`; a container with one damaged entry `deviation_count=1`, `corrupt_entry\|audio/broken.wav`; `src/gui/TrackRenderMenu.cpp:175-192` |
| "a file with a damaged project.xml is refused with a message listing the problems" | typed refusal `invalid_args` whose message names the parse failure (and every container deviation when there are any) | probe: `"the document could not be parsed: Premature end of document."`; `src/core/ControlCommandsDawProject.cpp:97-110`; `tests/src/core/DawProjectDeflateImportTest.cpp:498` |
| "look at the dialog" | in an agent instance there is no dialog: the same text goes to `qWarning` | `src/gui/TrackRenderMenu.cpp:62-63`, `:198-201`; `include/UnattendedRun.h:43-51`; `tests/control_socket_harness.py:254-258` |

## Evidence from the real binary (this session)

`probe-dawproject-4.log` — `build/zene` started exactly as the harness starts it
(`--control-socket`, offscreen, Dummy device), the sweep's three fixtures rebuilt the
way `ux-sweep/gui.py seed_fixtures` builds them, driven through the command the File
menu item sends:

```
== import the sweep's DEFLATE fixture (deflate-session.dawproject)
   ok=True
   track_count=4 clip_count=0 note_count=0
   entry_count=2 deflated_entry_count=2 referenced_file_count=0
   deviation_count=0
   tracks before: [('TripleOscillator', 'instrument'), ('Sample track', 'sample'), ('Pattern 0', 'pattern'), ('Automation track', 'automation')]
   tracks after:  [('TripleOscillator', 'instrument'), ('Sample track', 'sample'), ('Pattern 0', 'instrument'), ('Automation track', 'automation')]

== import a DEFLATE fixture with one damaged entry (damaged-entry.dawproject)
   ok=True
   track_count=4 clip_count=0 note_count=0
   entry_count=3 deflated_entry_count=0 referenced_file_count=0
   deviation_count=1
   deviation {'detail': "entry 'audio/broken.wav': its DEFLATE stream is damaged", 'entry': 'audio/broken.wav', 'kind': 'corrupt_entry'}

== import the sweep's damaged project.xml fixture (damaged-project-xml.dawproject)
   ok=False
   error.kind='invalid_args'
   error.message="the document could not be parsed: Premature end of document."
```

The `deflated_entry_count: 2` is the DEFLATE half of the control (both entries of the
fixture are DEFLATE); the `deviation_count: 1` case is the report the dialog would list.

## Test matrix

| path | case | how it is proven | result |
|---|---|---|---|
| normal | a STORE and a DEFLATE container of the same entries import to the same project state | `DawProjectDeflateImportTest::storeAndDeflateImportToTheSameProjectState` | passed (`test-1.log`) |
| normal (this fixture) | importing an export of the live fresh session leaves four tracks and reports nothing | probe, `probe-dawproject-4.log` | measured: 4 tracks, 0 deviations |
| failure | a damaged entry is listed and the readable content still imports | `DawProjectDeflateImportTest::everyDeviationIsListedAndTheReadableContentStillImports` | passed (`test-1.log`) |
| failure (refusal) | a damaged `project.xml` is refused, typed, listing everything | `DawProjectDeflateImportTest::anUnusableProjectEntryRefusesAndListsEverything`; probe | passed; probe refused with the parse sentence |
| exhaustion | per-entry and total decompression bounds (an entry that inflates past its claim) | `DawProjectDeflateImportTest::everyDeviationIsListedAndTheReadableContentStillImports` (`oversized_entry`) | passed |
| reconfiguration | the notice text: empty for a clean container, one line per deviation otherwise | `TrackRenderMenuTest::theMenusOfferTheRightItems` | passed (`test-1.log`) |
| lifecycle | export → read → import → a query → undo → quit all answer and the session survives the replace | `ControlImportLifetime` | passed (`test-2.log`) |
| audio thread | none of this runs there: the reader and the dialog live on the caller's (GUI/command) thread; no code changed at all | n/a: no product change | n/a |
| platforms | no change, so no new platform surface | n/a | n/a |

No regression test was added: there is no product change to guard, and the required
regression test for a fix does not apply to a FALSE-POSITIVE. The tests above are the
existing ones that cover the behaviour the control names; I ran them on this branch.

## Commands and exit codes (all run this session)

Every path below is
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-import-a-dawproject-file-deflate-e7d694fc07a6.r1/logs/`.

`W` is `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1201-session-import-a-dawproject-file-deflate-e7d694fc07a6`;
`L` is the log folder above.

| what | command | exit |
|---|---|---|
| build `zene` and the DAWproject tests from this tree | `cmake --build $W/build --target zene DawProjectDeflateImportTest DawProjectInterchangeRoundTripTest -j4 > $L/build-1.log 2>&1` | 0 |
| build the three test binaries | `cmake --build $W/build --target DawProjectDeflateImportTest DawProjectInterchangeRoundTripTest TrackRenderMenuTest -j4 > $L/build-2.log 2>&1` | 0 |
| the covered tests | `cd $W/build/tests && ctest -R '^(DawProjectDeflateImportTest\|DawProjectInterchangeRoundTripTest\|TrackRenderMenuTest)$' --output-on-failure > $L/test-1.log 2>&1` | 0 (3/3 passed) |
| the import lifetime (export → read → import → undo → quit) | `cd $W/build/tests && ctest -R '^ControlImportLifetime$' --output-on-failure > $L/test-2.log 2>&1` | 0 (1/1 passed) |
| the sweep's fixtures through the real binary | `cd $L && QT_QPA_PLATFORM=offscreen python3 probe-dawproject.py $W/build/zene $L/probe-fixtures > $L/probe-dawproject-4.log 2>&1` | 0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $W > $L/gates-1.log 2>&1` | 0 |
| completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py $W gui-1201-session-import-a-dawproject-file-deflate-e7d694fc07a6 > $L/submit-check-2.log 2>&1` | 0 |

`gates-1.log` (`RESULT: PASS`, exit 0):

```
feature-check kads-gui-1201-session-import-a-dawproject-file-deflate-e7d694fc07a6 (base e7d694fc0, 1 changed files)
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

`submit-check-2.log` (`RESULT: PASS - submit`, exit 0) — the check run on the final tree; `submit-check-1.log` is the earlier run with the same five PASS rows:

```
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-gui-1201-session-import-a-dawproject-file-deflate-e7d694fc07a6.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
RESULT: PASS - submit
```

The five ASK items it prints are answered one by one below.

The three earlier probe runs (`probe-dawproject-1.log` … `-3.log`) are kept: their
"no `dawproject` line in the app log" check was wrong (the probe sends the command the
menu item sends, so the menu's `qWarning` cannot appear), and their damaged-entry
fixture was not actually patched to DEFLATE until `-4`. Nothing in this report rests on
them.

## Self-check

**ASK 1 — "The regression test FAILS with your product change reverted and PASSES with
it (exit codes)."** Not applicable: the verdict is FALSE-POSITIVE and no product file
changed (`git diff e7d694fc0..HEAD --name-only` is this report alone), so there is no
product change to revert. The tests that already cover the behaviour were run on this
branch: `ctest -R '^(DawProject…|TrackRenderMenuTest)$'` EXIT=0, 3/3 passed
(`test-1.log`), and `ControlImportLifetime` EXIT=0, 1/1 passed (`test-2.log`).

**ASK 2 — "The test is deterministic: no wall-clock timing, sleeps or races."** No test
was added. The evidence I added is a probe over the control socket: every wait in
`tests/control_socket_harness.py` is bounded, the fixtures are built from fixed bytes,
and the reply fields compared (`track_count`, `deviation_count`, `deviations`) do not
depend on time or ordering.

**ASK 3 — "The fix is at the cause and complete: every caller and sibling checked."**
No fix. For completeness of the verdict I checked both paths that reach the two
behaviours: the command (`dawproject.import`, `dawproject.read`) and the GUI action
(`Import DAWproject...`), plus the notice builder both use
(`src/gui/TrackRenderMenu.cpp:175-192`). `dawproject.read` returns the same deviations
(`tests/src/core/DawProjectDeflateImportTest.cpp:457-461`), and the export direction is
the same `dawproject.*` group with its own tests
(`DawProjectInterchangeRoundTripTest`, EXIT=0).

**ASK 4 — "No collateral damage."** Nothing changed, so nothing to damage. Old
projects, saved data, limits and other callers are untouched; `git status` is clean
apart from the report commit.

**ASK 5 — "If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or
the intended contract that shows it."** See "Verdict": replace semantics
(`src/core/DawProjectSession.cpp:593-594`, `:619`; `src/core/ControlCommandsDawProject.cpp:479`),
the unattended-run contract (`include/UnattendedRun.h:43-51`,
`src/core/UnattendedRun.cpp:81-83`) and its two call sites
(`src/gui/TrackRenderMenu.cpp:62-63`, `:198-201`), the notice builder and the refusal
list (`src/gui/TrackRenderMenu.cpp:175-192`,
`src/core/ControlCommandsDawProject.cpp:97-110`), and the written contract
(`docs/DAWPROJECT-INTERCHANGE.md:167`).

**Sibling commands.** No command file changed. For the group the finding names:
`dawproject.import` and `dawproject.read` were both driven by the probe and by the
tests; `dawproject.export` and `dawproject.convention` are untouched.

**What I did not do.** I did not drive the visible GUI: there is no display on this
box (`QT_QPA_PLATFORM=offscreen`), and an instance with `--control-socket` is an agent
instance by definition, which is exactly the condition under which the dialog is
suppressed. The human branch is therefore evidenced by code (`QMessageBox::warning` at
`src/gui/TrackRenderMenu.cpp:63` and `:201`) and by the unit test of the text it shows,
not by a screenshot.

## Other findings (not fixed here)

1. **A `Pattern` track comes back as an `Instrument` track.** The probe shows
   `('Pattern 0', 'pattern')` before an import of the session's own export and
   `('Pattern 0', 'instrument')` after, with `loss.unmapped_track_types: 0`. This is
   documented lossy behaviour, not a defect (LOSSY #5,
   `docs/DAWPROJECT-INTERCHANGE.md:313`: `instrument` and `pattern` both map to
   `notes`, and `notes` reads back as `instrument`; `unmappedTrackTypes` counts only a
   format value with no LMMS counterpart). Recorded here because it is the one visible
   difference in those four rows.
2. **The GUI sweep cannot observe any dialog-based control.** `ux-sweep/gui.py:218`
   starts every instance through `control_socket_harness.start_instance`, which always
   passes `--control-socket` (`tests/control_socket_harness.py:254-258`), so
   `isUnattendedRun()` is always true there and every modal is logged instead of shown.
   A control whose expected text says "look at the dialog" can never pass in that
   harness. The harness fix (assert on the command reply or the app's stderr, or launch
   a human-mode instance for dialog cases) is outside this worktree and outside this
   finding.
