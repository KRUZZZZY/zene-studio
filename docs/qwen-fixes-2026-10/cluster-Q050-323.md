IMPLEMENTED

Task-indexed quick-start and area reference (Q050-323). Round 2 addresses the round-1 review: the Hand Off
menu path is corrected, and navigation is now proven in the rendered manual by reading where the view lands —
never by searching for the destination text.

## Acceptance

| Criterion | Test | Exit |
|---|---|---|
| Add a searchable quick-start organized around common tasks and a reference section for each major area. | `HelpAccessTest::theQuickStartIsSearchableAndReachesEveryArea` — eleven task headings (`task-first-beat` … `task-access-keyboard`) present and each found through the real Find field (`findInManual`); the twelve `<h2>` area references remain. | `0` (r2 logs/test-6-green.log) |
| Verify the in-app manual navigation reaches every task and reference section and links to relevant commands and tours. | `HelpAccessTest::everyTaskAndReferenceIsReachedInTheRenderedManual` — for **every** task anchor and **every** area anchor: `scrollManualTo` in the real Help window, then `manualAnchorAtView()`/`manualAnchorAtCursor()` (the named anchor at the top of the viewport, read from the rendered blocks) equals the requested anchor, and `scrollManualToTitle(heading)` lands on the same anchor. A task's "The launcher" reference link is then **clicked** (`QTest::mouseClick` on the manual viewport) and the view is at `launch` before any find; the after-click capture is taken immediately after the click. `app.help` with `topic=task-mix-export` is verified the same way — anchor at the view right after the command, `findInManual` never called — and an unknown task is refused `NotFound`. Tour links (`tour:first-beat` etc.) remain covered by `theQuickStartToursAreLinksThatStartTheirTour`. | `0` (r2 logs/test-6-green.log; captures logs/capture/) |
| Review task steps against the merged UI and command surface before shipping the manual. | `HelpAccessTest::everyTaskCitesRealCommandsAndLinksItsArea` checks every `<code>` command a task cites against the live `ControlRegistry::hasCommand` (not the snapshot file) and rejects the wrong `Project > Hand Off` path (the real entry is Project tools > Hand Off, `ShellChrome.cpp:247` populates it from `ShellCommandMenus.cpp:504`); `ControlCommandsSnapshot` (r1 logs/test-snapshot.log, exit `0`) holds the committed snapshot against the live binary. | `0` |

Negative controls (each run individually, then restored): (A) `scrollManualTo` made to return false without
scrolling → `everyTaskAndReferenceIsReachedInTheRenderedManual` fails (`task-first-beat does not scroll`),
exit `8` (r2 logs/test-3-negA.log); (B) `app.help`'s task-anchor acceptance removed → the agent assertion
fails (`the manual has no topic 'task-mix-export'`), exit `8` (r2 logs/test-4-negB.log); (C) the internal-link
scroll in `followManualLink` removed → the clicked-link destination check fails (`Compared values are not the
same`, view stays at the task) and the pre-existing internal-link test fails, exit `8`
(r2 logs/test-5-negC.log). Restored: build exit `0`, `ctest -R '^HelpAccessTest$'` exit `0`
(r2 logs/build-6-green.log, logs/test-6-green.log). Round 1's manual-revert red (exit `8`) is superseded by
these three navigation-specific controls.

## Self-check

- Each new test FAILS with the product change reverted, then PASSES restored? Yes — three independent
  behaviour removals above (scroll, agent acceptance, clicked-link scroll), each exit `8` with the test naming
  the destination it expected, each restored to exit `0`. The destination is read from the rendered document's
  anchor at the viewport top (`HelpCenter::manualAnchorAtView`, walking `QTextBlock` anchor names), so a
  search through the document cannot fake it: `findInManual` is not called in the navigation test at all.
- Every acceptance criterion proven by a test you ran? Yes — the three tests in the table, all in
  `HelpAccessTest`, exit `0` (31 tests passing). Per-criterion mapping in `docs/050-features/Q050-323.md`.
- One undo step per edit; honest reversibility? No new command and no mutating change: `app.help` stays
  `not_mutating` (its handler only opens/scrolls the Help window). `ReversibilityContractTest` exit `0`
  (r1 logs/test-rev.log); the A16 histogram line is unchanged because no command row was added or removed.
- Nothing on the audio thread? Yes — changes are in `HelpCenter`/`HelpTasks`/`ControlCommandsHelp` (GUI-thread
  help window) and static HTML. No allocation, lock, I/O or signal on any audio path; `feature_check.py`
  realtime scan passes.
- Old projects load/render; new data round-trips? No project format, song, or data change at all — only the
  bundled manual HTML, help-window navigation, and `app.help`'s topic acceptance. Old projects are untouched
  by construction; there is no new persisted data.
- Completeness / real paths and edge cases? GUI path: every task and area anchor is scrolled to in the real
  Help window and the anchor at the viewport top is compared after each scroll and after its heading jump;
  one reference link is clicked and the destination heading is checked before any find. Screenshots:
  `manual-quickstart-task-link.png` (the launch task with its Reference links, before the click) and
  `manual-launcher-reference.png` (immediately after the click: "The launcher" heading at the top, no search
  highlight — the round-1 capture was taken after a find and is replaced). Agent path: `app.help` with
  `topic=task-mix-export` verified by the anchor at the view, unknown `task-no-such-task` refused `NotFound`.
  Edge cases: the repeated "The launcher" text (nav and task) is disambiguated by href in `linkPoint`; the
  bogus `zene.command` citation (Lua bridge name) is the one documented exception to the live-registry check;
  the wrong `Project > Hand Off` path (both occurrences) is corrected to Project tools and pinned by the test.
- GUI test drives the visible control and the same registered command? The click drives the manual's own link
  widget through `followManualLink` → `scrollToAnchor` (the same code the nav links use), and the agent half
  drives the registered `app.help` command through `ControlRegistry::invoke`. Undo depth does not apply:
  opening help is `not_mutating` interface state, so there is no undo step to count; the test instead asserts
  the rendered anchor at the view and the typed `NotFound` refusal.
- Qt 5.15 / MSVC / macOS < 10.15 portability? No Qt-6-only API: uses `QTextCharFormat::anchorNames()`,
  `QTextCursor::block()` and `QTextBlock` iteration (all Qt 5.15); the one `Qt::SkipEmptyParts` use from round 1
  stays guarded (`#if QT_VERSION >= QT_VERSION_CHECK(6,0,0)`), `<algorithm>` added for `std::all_of`. No
  Windows-macro identifiers, no `std::filesystem`, no POSIX-only calls.

Snapshot: unchanged from round 1 — the brief's `snapshot_live.py` path under `research/` does not exist on
this box (r1 logs/snapshot.log, exit `2`), so the surface was captured from a live `build/zene` over the
control socket with the shared `tests/control_socket_harness.py` (940 commands, `wasm.*` out) and
`tools/mcp-zene-control/snapshot_commands.py --from-file`. Only the `app.help` entry was updated (1 line)
because the committed snapshot is stale in 21 unrelated entries from the merged train; ids and counts are
unchanged (940 / 78), so `tests/doc-figures-gate.py` passes and the README canary needs no update. Round 2
changes no command metadata (only tests, manual text, and viewport-anchor readers), so no regeneration was
needed this round.
