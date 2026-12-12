IMPLEMENTED

Task-indexed quick-start and area reference (Q050-323).

## Acceptance

| Criterion | Test | Exit |
|---|---|---|
| Add a searchable quick-start organized around common tasks and a reference section for each major area. | `HelpAccessTest::theQuickStartIsSearchableAndReachesEveryArea` — eleven task headings (`task-first-beat` … `task-access-keyboard`) present and each found through the real Find field (`findInManual`); the twelve `<h2>` area references remain. | `0` (`ctest -R '^HelpAccessTest$'`, logs/test-9-final.log) |
| Verify the in-app manual navigation reaches every task and reference section and links to relevant commands and tours. | `HelpAccessTest::everyTaskCitesRealCommandsAndLinksItsArea` + `aTaskLinkAndAppHelpReachTheirSection` — every cited command registered live, every task links a real area, the eleven together reach all twelve areas, the reference finds the launcher by "launch cells" and the quick start by `task-launch-cells`; a clicked task reference link moves the real Help window to the launcher section (`manual-launcher-reference.png`), `app.help` at `task-mix-export` opens there, unknown task refused `NotFound`; tour links (`tour:first-beat` etc.) covered by the existing `theQuickStartToursAreLinksThatStartTheirTour`. | `0` (logs/test-9-final.log; captures logs/capture/) |
| Review task steps against the merged UI and command surface before shipping the manual. | Same tests check every `<code>` command a task cites against the live `ControlRegistry::hasCommand` (not the snapshot file); steps were verified against the merged manual sections and `ControlCommandsSnapshot` (exit `0`, logs/test-snapshot.log) holds the committed snapshot against the live binary. | `0` |

Red/green proof: with `data/manual/index.html` reverted to the six-task version (product code kept),
`ctest -R '^HelpAccessTest$'` exits `8` (logs/test-5-red.log); restored, exit `0`
(logs/test-6-green.log). With the product-code hunks reverted (`include/HelpCenter.h`,
`src/gui/ControlCommandsHelp.cpp`, `src/gui/HelpCenter.cpp`, `src/gui/HelpTasks.cpp`) the build exits `2`
(logs/build-5-red.log, new `HelpCenter` members absent); restored, build and test exit `0`
(logs/build-6-green.log, logs/test-7-final-green.log, logs/test-9-final.log).

## Self-check

- Each new test FAILS with the product change reverted, then PASSES restored? Yes — manual-only revert:
  `ctest -R '^HelpAccessTest$'` exit `8` (test-5-red.log), restored exit `0` (test-6-green.log). Product-code
  revert fails to build (exit `2`, build-5-red.log) because the test drives new `HelpCenter::scrollManualTo` /
  `manualScroll`; restored exit `0` (build-6-green.log). Note the manual test reads the source-tree manual via
  the search path, so the manual revert alone is a true runtime red.
- Every acceptance criterion proven by a test you ran? Yes — the three tests above, all in
  `HelpAccessTest`, exit `0` (29→31 tests passing, logs/test-8-verbose.log). Per-criterion mapping is in
  `docs/050-features/Q050-323.md`.
- One undo step per edit; honest reversibility? No new command and no mutating change: `app.help` stays
  `not_mutating` (its handler only opens/scrolls the Help window). `ReversibilityContractTest` exit `0`
  (logs/test-rev.log); the A16 histogram line is unchanged because no command row was added or removed.
- Nothing on the audio thread? Yes — changes are in `HelpCenter`/`HelpTasks`/`ControlCommandsHelp` (GUI-thread
  help window) and static HTML. No allocation, lock, I/O or signal on any audio path; `feature_check.py`
  realtime scan passes.
- Old projects load/render; new data round-trips? No project format, song, or data change at all — only the
  bundled manual HTML, help-window navigation, and `app.help`'s topic acceptance. Old projects are untouched
  by construction; there is no new persisted data.
- Completeness / real paths and edge cases? GUI path: the test clicks a task's "The launcher" reference link in
  the real Help window (`QTest::mouseClick` on the manual viewport) and checks the scroll moved and
  `findInManual` reaches the launcher text; screenshots `manual-quickstart-task-link.png` (before click: the
  new tasks) and `manual-launcher-reference.png` (after: "The launcher" section, "quantisation" highlighted).
  Agent path: `app.help` with `topic=task-mix-export` returns ok and the manual is at that task; unknown
  `task-no-such-task` is refused `NotFound`. Edge cases tried: the snapshot/live `hasCommand` check caught one
  bogus citation (`zene.command`, the Lua bridge name, now the one documented exception), the phrase search
  ("launch cells") and the anchor search (`task-launch-cells` matching a group-less quick-start section), and
  a repeated link text ("The launcher" also in the nav) handled by scanning for the anchor with the right href.
- GUI test drives the visible control and the same registered command? The click drives the manual's own link
  widget through `followManualLink` → `scrollToAnchor` (the same code the nav links use), and the agent half
  drives the registered `app.help` command through `ControlRegistry::invoke`. Undo depth does not apply:
  opening help is `not_mutating` interface state, so there is no undo step to count; the test instead asserts
  the visible scroll position and the typed `NotFound` refusal.
- Qt 5.15 / MSVC / macOS < 10.15 portability? No Qt-6-only API: the one `Qt::SkipEmptyParts` use is guarded
  (`#if QT_VERSION >= QT_VERSION_CHECK(6,0,0)` with `QString::SkipEmptyParts` for Qt 5); `std::all_of` needs
  `<algorithm>` (added). No Windows-macro identifiers, no `std::filesystem`, no POSIX-only calls. (Originating
  fixed: `scrollManualTo`'s anchor check was first written against `QTextDocument::find` of the anchor text —
  anchors are not text — and now measures the actual scroll, which is also the user-visible behaviour.)

Snapshot: the brief's `snapshot_live.py` path under `research/` does not exist on this box (exit `2`,
logs/snapshot.log), so the surface was captured from a live `build/zene` over the control socket with the
shared `tests/control_socket_harness.py` (940 commands, `wasm.*` out, logs/capture.log) and
`tools/mcp-zene-control/snapshot_commands.py --from-file`. Only the `app.help` entry was updated
(1 line) rather than the whole regenerated file, because the committed snapshot is stale in 21 unrelated
entries from the merged train; a full rewrite would smuggle other lanes' drift into this unit. Ids and counts
are unchanged (940 / 78), so `tests/doc-figures-gate.py` passes (exit `0`, logs/docfigures.log) and the README
canary needs no update. `ControlCommandsSnapshot` passes on ids (exit `0`); the 21 stale entries remain a
train-level regeneration task, recorded in `docs/050-features/Q050-323.md` Known limits.
