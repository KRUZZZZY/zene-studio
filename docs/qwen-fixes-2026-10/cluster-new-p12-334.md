FIXED

# Cluster new-p12-334: missing project media was detected by the translated word

Verdict: **FIXED** — a real bug, fixed at the cause (`src/gui/BrowserResults.cpp`), with a regression test
that fails without the change and passes with it, and a GUI capture of the changed entry point.

## What the bug was (evidence, current tree)

- **The wire value is stable.** Project Media writes the row's `kind` as the literal `"missing"` (and
  `"audio"` otherwise): `src/gui/BrowserSearchViewMedia.cpp:109-110`. It is the only producer of that kind;
  the Kind column shows the raw value for every kind (`rowOf`'s `setText(Kind, …)`,
  `src/gui/BrowserResults.cpp:107`), so `"missing"` in a row is a wire value, never a translated label.
- **The guards compared it to a translated string.** Before this change those three lines were
  `kind == BrowserSearchView::tr("missing")` (`src/gui/BrowserResults.cpp:143`, `:188`, `:197` at
  `005dcb2171`): `dragOut` (a press-drag from either list), `BrowserResultActions::loadPath` (Enter,
  Shift+Enter through `load()` at `:185`, and the menu lambda), and `addLoadEntry` (the row menu
  `showRowMenu` builds, `src/gui/BrowserSearchViewMedia.cpp:233`). `tr()` is locale-dependent: in the
  installed Qt 6.12.0 header `QTranslator::translate()` is `virtual`, and a reimplementation answering the
  word turns the comparison into `"missing" == "fehlt"` — false — so a translated interface offered a
  missing project asset for load and drag and `browser.load` then refused it with
  "`… is not a file`" on the status line.
- **Why it is real even though today's catalogs do not translate the word.** `lupdate` extracts
  `BrowserSearchView::tr("missing")` into the `lmms::gui::BrowserSearchView` context, so the first locale
  that translates the word disables all three guards at once. The RED run below drives that state with a
  `QTranslator` subclass (the seam the Qt documentation names for programmatic translations) and fails
  exactly as a translated build would.
- **The fix.** One helper, one place, three callers: `bool isMissing(const QString& kind)` compares the
  stable wire value (`src/gui/BrowserResults.cpp:57-61`), used at `:147` (`dragOut`), `:192` (`loadPath`)
  and `:201` (`addLoadEntry`). The now-unused `#include "BrowserSearchView.h"` went with it. No displayed
  text changed: the Kind column never translated any kind, so translating only this one cell would make it
  disagree with its siblings (`audio`, `preset`, `project`, `midi` are all shown as they are).

## Test matrix

| Path | What covers it |
|---|---|
| Normal (a present audio row is still loadable) | the new test asserts the same menu builder still adds the Load entry for an `audio` row; `LibraryMenusTest` loads an audio result onto a track and onto a sample track (EXIT 0, `test-4-family.log`) |
| Failure (the bug: a translated interface, a missing row) | `BrowserProjectMediaTest::aTranslatedInterfaceStillRefusesAMissingRow` — Enter emits no `failed`, adds no track, and the row menu offers no Load entry |
| Exhaustion / reconfiguration | none: the guard is a pure string comparison, with no limit, queue, cache or regenerated state to exhaust; every entry point is reached from a fresh list |
| Audio thread | untouched: the change is in GUI code only; nothing was added to process/render paths |
| Platforms | `QTranslator::translate(const char*, const char*, const char*, int) const` is virtual and identical in Qt 5.15 and 6 (Qt 6 docs, `qtranslator.html#translate`); only `QLatin1String` comparisons were added, no Qt-6-only API |

## Commands and exit codes

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-334`, branch
`bugs/qwen-new-p12-334`, base `005dcb2171`. Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-334.r1/logs` (`LOG` below); each log has its exit code
in the matching `.exit` file.

| Step | Command (from `<worktree>` unless noted) | EXIT |
| --- | --- | --- |
| Build the test (first draft) | `cmake --build build --target BrowserProjectMediaTest -j4 > LOG/build-1-red.log 2>&1` | 0 |
| RED, first draft | `cd build/tests && ctest -R '^BrowserProjectMediaTest$' --output-on-failure > LOG/test-1-red.log 2>&1` | 8 — failed on the seam, not the bug: the translator matched context `BrowserSearchView`, but moc's context is `lmms::gui::BrowserSearchView`. The test was corrected to key on the word; see the corrected RED below. |
| Build (corrected test, still pre-fix) | `cmake --build build --target BrowserProjectMediaTest -j4 > LOG/build-2-red.log 2>&1` | 0 |
| **RED (corrected test, pre-fix)** | `cd build/tests && ctest -R '^BrowserProjectMediaTest$' --output-on-failure > LOG/test-2-red.log 2>&1` | **8** — `FAIL! : aTranslatedInterfaceStillRefusesAMissingRow() Actual (failures.count()): 1 / Expected (0): 0`, `BrowserProjectMediaTest.cpp(214)`; `Totals: 4 passed, 1 failed` |
| Build (fix applied) | `cmake --build build --target zene BrowserProjectMediaTest -j4 > LOG/build-3-green.log 2>&1` | 0 |
| **GREEN** | `cd build/tests && ctest -R '^BrowserProjectMediaTest$' --output-on-failure > LOG/test-3-green.log 2>&1` | **0** (1/1) |
| GREEN, named | `cd build/tests && QT_QPA_PLATFORM=offscreen ./BrowserProjectMediaTest aTranslatedInterfaceStillRefusesAMissingRow > LOG/test-3-green-named.log 2>&1` | 0 — `Totals: 3 passed, 0 failed` |
| Family build | `cmake --build build --target LibraryMenusTest BrowserDragUrlTest -j4 > LOG/build-4-family.log 2>&1` | 0 |
| **Family** | `cd build/tests && ctest -R '^(BrowserProjectMediaTest|LibraryMenusTest|BrowserDragUrlTest)$' --output-on-failure > LOG/test-4-family.log 2>&1` | **0** — 3/3 passed (LibraryMenusTest 6.21 s, BrowserDragUrlTest 2.62 s) |
| 4b save patch | `git diff -- src/gui/BrowserResults.cpp > LOG/fix.patch` (`LOG/proof-4b.exit`: `SAVE_PATCH_EXIT=0`, 2874 bytes) | 0 |
| 4b revert | `git apply -R LOG/fix.patch` (`APPLY_R_EXIT=0`) | 0 |
| 4b build reverted | `cmake --build build --target zene BrowserProjectMediaTest -j4 > LOG/build-5-reverted.log 2>&1` (`BUILD_REVERTED_EXIT=0`) | 0 |
| **4b RED (product change reverted)** | `cd build/tests && ctest -R '^BrowserProjectMediaTest$' --output-on-failure > LOG/test-5-red-proof.log 2>&1` (`TEST_RED_PROOF_EXIT=8`) | **8** — same assertion, `Actual 1 / Expected 0`, `Totals: 4 passed, 1 failed` |
| 4b reapply | `git apply LOG/fix.patch` (`APPLY_EXIT=0`) | 0 |
| 4b build reapplied | `cmake --build build --target zene BrowserProjectMediaTest -j4 > LOG/build-6-reapplied.log 2>&1` (`BUILD_REAPPLIED_EXIT=0`) | 0 |
| **4b GREEN (restored)** | `cd build/tests && ctest -R '^BrowserProjectMediaTest$' --output-on-failure > LOG/test-6-green-proof.log 2>&1` (`TEST_GREEN_PROOF_EXIT=0`) | **0** — `100% tests passed out of 1` |
| GUI harness build | `cmake --build build --target BrowserMissingMediaCaptureTest -j4 > LOG/build-7-capture.log 2>&1` | 0 |
| **GUI harness run** | `cd build/tests && QWEN_CAPTURE_DIR=LOG QT_QPA_PLATFORM=offscreen ./BrowserMissingMediaCaptureTest > LOG/gui-harness-2.log 2>&1` | **0** — `Totals: 3 passed, 0 failed`; both captures rendered by `window.screenshot` at 1600x1000 |
| **Gates** | `FEATURE_CHECK_LOG_DIR=LOG/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOG/gates-1.log 2>&1` | **0** — `RESULT: PASS` (fork-sources 0, all-sources-reproduce 0, no-upstream-regression 0, check-namespace 0, no-tautology 0, doc-figures 0, complexity "no new item in your files", file-length "no new item in your files") |

The whole 4b sequence is the script `LOG/proof-4b.sh`; its `.exit` file holds the seven exit codes quoted
above.

The new capture harness needed its CMake target, and this lane may not configure by hand
(`cmake -S . -B build` is refused by the shared build guard: `LOG/configure-1.log`, EXIT 97). The build
tree's own `cmake_check_build_system` re-ran when `tests/CMakeLists.txt` changed, so
`LOG/build-8-check.log` (EXIT 0) registered and built `zene` with the new target listed; the harness build
above is from that tree. Nothing outside the worktree was reconfigured.

## GUI evidence (the changed entry point, driven)

`tests/src/gui/BrowserMissingMediaCaptureTest.cpp` is the capture harness (the pattern
`InspectorAddInsertCaptureTest.cpp` uses): it starts the REAL `GuiApplication`, shows the main window, picks
the shell Browser panel's own "Search" source, **clicks that view's "Project Media" button**, selects the
row of a reference whose file is not on disk, installs the translator that answers `tr("missing")` with
`"fehlt"`, presses **Enter on the results view** (the changed entry point) and builds the row menu's Load
entry through the same `addLoadEntry` the context menu calls. Selecting the row also asks the panel's
waveform preview for the file (`browser.peaks`), which refuses a path that is not there; only the tree's
own `currentItemChanged` is held off so the capture shows the load path and not the peaks message.

| Artifact | sha256 | What it shows |
| --- | --- | --- |
| `LOG/project-media-missing-before.png`, 1600x1000 | `61753c912543d31789dbb9786741b7a153b8a89e0c4de87cee52061db71c17cc` | the Search source after the button click: `Project Media: 0 unused, 1 missing, 1 external`, rows `used.wav audio / gone.wav missing / external.wav audio` |
| `LOG/project-media-missing-after.png`, 1600x1000 | `b68bab985ef52f8985f177a7579a6f90d778ed70b3ab6653ffad90764fa24eb9` | the same list one Enter later: `gone.wav` current, the status line still the Project Media summary (no "is not a file"), no track added |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted:
  `git apply -R LOG/fix.patch` (EXIT 0), rebuilt (`build-5-reverted.log`, EXIT 0), `ctest -R
  '^BrowserProjectMediaTest$'` **EXIT 8** (`test-5-red-proof.log`: `Actual (failures.count()): 1`,
  `Expected (0): 0`). Restored: `git apply LOG/fix.patch` (EXIT 0), rebuilt (`build-6-reapplied.log`, EXIT
  0), same `ctest` **EXIT 0** (`test-6-green-proof.log`). The first RED attempt (`test-2-red.log`) is the
  same failure against the un-reverted tree.
- **The test is deterministic.** No timers, sleeps, threads or wall-clock reads. The seam is a
  `QTranslator` subclass whose `translate()` returns `"fehlt"` for the source word `"missing"` (the
  documented way to insert translations programmatically), installed for the test and removed by an RAII
  object. The fixture is a `QTemporaryDir` whose missing file is never created (`QVERIFY(!QFileInfo::exists(gone))`);
  the oracle is a `QSignalSpy` count and a `QMenu::actions()` size, both synchronous under
  `QTest::keyClick`.
- **The fix is at the cause and complete.** The wire kind has exactly one producer
  (`BrowserSearchViewMedia.cpp:109-110`), and all three consumers of it are converted together: `dragOut`
  (`:147`, reached from `pressRow` for both the results tree and the gallery), `loadPath` (`:192`, reached
  from `load()` for Enter/Shift+Enter and from the menu lambda) and `addLoadEntry` (`:201`, reached from
  `showRowMenu`). The other kind comparisons in the file already used literals (`loadCommand`, `kindIcon`,
  `dragKey`), and `preview()` refuses every non-`audio` kind, so Space is unaffected. A repo-wide search for
  `tr("missing")` now returns nothing.
- **No collateral damage.** Old projects and saved data are untouched (no file format, no reader, no
  writer). The guard fires for exactly the same string as before in an untranslated UI, so nothing that
  used to load stops loading; `LibraryMenusTest` (audio result onto a track and a sample track, undo),
  `BrowserDragUrlTest` (every file key's drag) and the three other `BrowserProjectMediaTest` cases still
  pass (`test-4-family.log`, EXIT 0). No limit or check was added.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable — the verdict is FIXED, and the pre-fix lines
  (`005dcb2171` version of `src/gui/BrowserResults.cpp:143`, `:188`, `:197`) are quoted above.
- **Realtime, undo and commands.** GUI thread only; nothing was added to process/render code (no
  allocation, lock, wait or log on the audio path). A refused load creates nothing, so no undo step is
  added; no control command was added or changed, so `ControlCommandsSnapshot` and the reversibility table
  are untouched. Registration: no new product file under `src/`/`include/`; the new test file is registered
  in `tests/all-sources.txt` (the manifest the other GUI capture harnesses use) and in
  `tests/CMakeLists.txt`, and `tests/upstream-modifications.txt` needs no entry because no inherited file
  was changed.
- **Unverified:** I did not run the whole `ctest` tree (the three test binaries above are the ones that
  cover this code); the ratchets' baseline work is the gate's own cached tree, and both reported "no new
  item in your files".

## Other findings

- `src/core/DataFile.cpp:3001` compares a template name with `SongEditor::tr("template")` /
  `SongEditor::tr("project")` — the same class of defect (a wire value compared to a translated word) in
  the template menu. Out of scope for this cluster; not changed.
- Selecting a Project Media row whose file is not on disk makes the Browser panel's waveform preview print
  "`<path> is not a file`" (`browser.peaks` through `WaveformPreview::setPath`). Unrelated to the load path
  this cluster fixes, and left as it is.
