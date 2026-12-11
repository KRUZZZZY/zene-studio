FIXED

# Cluster gui-1211: Save to Library appends .wav to a name that already ends in .wav

## Verdict and evidence (REAL)

- `src/core/ControlCommandsLibraryClips.cpp:233` (before the fix): `targetPath` unconditionally
  built the destination as `name + ".wav"` (audio) or `name + ".mid"` (MIDI).
- The session-launcher menu (`src/gui/SessionGridMenus.cpp:223-227`) prefills the command form's
  `name` default with the cell's own name; a seeded/dropped cell named `Seed Intro kick.wav`
  therefore saved as `Seed Intro kick.wav.wav` when the default was accepted. The arrangement-clip
  menu does the same with the clip's name (`src/gui/LibraryCommandMenus.cpp:300-301`), and a socket
  caller typing the whole file name hits the same path. `cellEntryName`
  (`src/core/ControlCommandsLibraryClips.cpp:371-376`) already strips the extension for its
  source-file fallback (`completeBaseName`) but not for the slot's own name, so the cell path was
  inconsistent as well as wrong.

## Fix

At the cause, in the one place every route shares: the new helper `libraryFileName`
(`src/core/ControlCommandsLibraryClips.cpp:221-225`), called by `targetPath` (line 243; sole
caller `saveClip` in the same file). A name that already ends in the entry's extension
(case-insensitive) is kept exactly; any other name gains the single extension as before. The
helper also keeps `targetPath`'s complexity within the gate (an inline ternary there took it to
CCN 11; `tests/complexity-gate.sh --check` passes, log `23`). This covers the launcher cell, the arrangement clip, the
MIDI sibling (`.mid` instead of doubling to `.mid.mid`), menu-prefilled defaults and explicit
socket `name` values, because all of them flow through `targetPath`. A name ending in a *different*
extension still gains the entry's extension (a MIDI save named `x.wav` writes `x.wav.mid`), plain
names are byte-identical to before, and the exists/symlink/overwrite checks, the one-step undo
(whose closures capture the computed path) and all refusals are unchanged. No control command was
added, nothing on the audio thread changed (this is a control-thread command handler), and no
project/data format changed.

## Regression tests

- `tests/src/gui/SessionLibrarySaveTest.cpp`, slot `aCellNameThatAlreadyEndsInWavIsNotDoubled`:
  drives the real launcher-cell menu (right-click populated audio cell, "Save to Library...",
  accepts the form's prefilled default `Seed Intro kick.wav`, clicks the form's Run button) and
  asserts `Clips/Seed Intro kick.wav` exists, `...kick.wav.wav` does not, one undo removes it, and
  an upper-case `Upper.WAV` name through the command is likewise not doubled. No sleeps or timing.
- `tests/src/core/LibraryBrowserTest.cpp`, slot `aMidiClipIsSavedIntoTheLibrary` (strengthened):
  the save name is now `riff.mid`; it asserts the file is exactly `riff.mid` (not `riff.mid.mid`),
  that a repeat save is refused at that path, and that `Lead.MID` is kept case-insensitively.
  Plain names still gaining `.mid` remain covered by that file's pre-existing saves (e.g.
  `replaced`, `unreadable`) and plain audio names by the pre-existing `kick` cell save in
  `SessionLibrarySaveTest`.

Both tests were compacted to fit the file-length gate (comments do not count there); the first
form of the tests is logs `01`/`02` below, the final form is proven by logs `31`-`38`.

## Commands and exit codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/gui-1211-session-save-a-populated-audio-launcher--3aa183147ae4.r1/logs)

| step | command | EXIT |
|---|---|---|
| RED build (first form) | `cmake --build build --target SessionLibrarySaveTest LibraryBrowserTest -j4 > logs/01-build-red.log 2>&1` | 0 |
| RED test (first form) | `ctest -R '^(SessionLibrarySaveTest\|LibraryBrowserTest)$' --output-on-failure > logs/02-test-red.log 2>&1` (from `build/tests`) | 8 (FAIL `aCellNameThatAlreadyEndsInWavIsNotDoubled` and FAIL the MIDI doubling check) |
| GREEN build | `cmake --build build --target zene SessionLibrarySaveTest LibraryBrowserTest -j4 > logs/03-build-green.log 2>&1` | 0 |
| GREEN test | `ctest -R '^(SessionLibrarySaveTest\|LibraryBrowserTest)$' --output-on-failure > logs/04-test-green.log 2>&1` | 0 |
| socket-level family | `ctest -R '^ControlSessionLibrarySave$' --output-on-failure > logs/09-test-control-session-library-save.log 2>&1` | 0 |
| feature-check (first form) | `python3 feature_check.py <worktree> > logs/10-feature-check.log 2>&1` | 1 (only FAIL: file-length — the test additions pushed two test files over 500 code lines; prompted the compaction above) |
| file-length after compaction | `bash tests/file-length-gate.sh --check > logs/11-file-length-check.log 2>&1` | 0 |
| GREEN build (compacted tests) | `cmake --build build --target SessionLibrarySaveTest LibraryBrowserTest -j4 > logs/12-build-green2.log 2>&1` | 0 |
| GREEN test (compacted) | `ctest -R '^(SessionLibrarySaveTest\|LibraryBrowserTest)$' --output-on-failure > logs/13-test-green2.log 2>&1` | 0 |
| 4b revert product fix (earlier inline form) | `git diff -- src/core/ControlCommandsLibraryClips.cpp > logs/fix.patch && git apply -R logs/fix.patch`, rebuild, retest | 0 / 0 / 8 (logs `14` build, `15` test: both regression tests FAIL) |
| 4b restore + GREEN (earlier inline form) | `git apply logs/fix.patch`, rebuild `zene` + both tests (log `16`), `ctest -R '^(SessionLibrarySaveTest\|LibraryBrowserTest)$'` (log `17`), `ctest -R '^ControlSessionLibrarySave$'` (log `18`) | 0 / 0 / 0 |
| complexity refactor | extracted `libraryFileName` helper so `targetPath` stays within CCN 10 (first completion-check run, log `21`, failed only on this); `bash tests/complexity-gate.sh --check > logs/23-complexity-check.log 2>&1` | 0 (PASS, no `targetPath`/`libraryFileName` regression) |
| determinism fix in GUI test | one run (log `28`) picked up an earlier test's still-open refused-save form via `visibleForm()` and read its `kick` default; the test now hides any stale visible form before triggering its own menu (no new code lines; file-length re-checked, log `30`, EXIT 0) | — |
| GREEN (final form) | `cmake --build build --target SessionLibrarySaveTest LibraryBrowserTest -j4 > logs/31-build-green4.log 2>&1`; `ctest -R '^(SessionLibrarySaveTest\|LibraryBrowserTest)$' > logs/32-test-green4.log 2>&1`; repeat `ctest -R '^SessionLibrarySaveTest$' > logs/33-test-session-repeat.log 2>&1` | 0 / 0 / 0 |
| 4b revert product fix (final form) | `git diff 956872bb3 -- src/core/ControlCommandsLibraryClips.cpp > logs/fix.patch && git apply -R logs/fix.patch` (patch against the base commit, so the revert reaches the buggy original, not the interim committed form); `cmake --build build --target SessionLibrarySaveTest LibraryBrowserTest -j4 > logs/34-build-without-fix4.log 2>&1`; `ctest -R '^(SessionLibrarySaveTest\|LibraryBrowserTest)$' --output-on-failure > logs/35-test-without-fix4.log 2>&1` | 0 / 0 / 8 (FAIL `aMidiClipIsSavedIntoTheLibrary` compared values; FAIL `aCellNameThatAlreadyEndsInWavIsNotDoubled` `'QFileInfo::exists(saved)' returned FALSE. (.../Clips/Seed Intro kick.wav)`) |
| 4b restore fix (final form) | `git apply logs/fix.patch`; `cmake --build build --target zene SessionLibrarySaveTest LibraryBrowserTest -j4 > logs/36-build-final4.log 2>&1`; `ctest -R '^(SessionLibrarySaveTest\|LibraryBrowserTest)$' --output-on-failure > logs/37-test-final4.log 2>&1`; `ctest -R '^ControlSessionLibrarySave$' --output-on-failure > logs/38-test-control-session-library-save4.log 2>&1` | 0 / 0 / 0 / 0 |
| feature-check (final) | `python3 feature_check.py <worktree> > logs/39-feature-check3.log 2>&1` | 0 (all 8 rows PASS, RESULT: PASS) |

## Self-check

Answers to the completion check's ASK items, with evidence:

1. *Regression test FAILS with the product change reverted and PASSES with it.* Yes — final-form
   4b: revert (`git apply -R logs/fix.patch`, patch taken against base `956872bb3`), rebuild
   (log `34` EXIT 0), test EXIT 8 (log `35`: FAIL `LibraryBrowserTest::aMidiClipIsSavedIntoTheLibrary`
   compared values; FAIL `SessionLibrarySaveTest::aCellNameThatAlreadyEndsInWavIsNotDoubled`
   `'QFileInfo::exists(saved)' returned FALSE. (.../Clips/Seed Intro kick.wav)`); restore
   (`git apply`, EXIT 0), rebuild `zene` + both test targets (log `36` EXIT 0), test EXIT 0
   (log `37`), socket-level `ControlSessionLibrarySave` EXIT 0 (log `38`).
2. *Deterministic: no wall-clock timing, sleeps or races.* Yes. Both tests are synchronous:
   `QTemporaryDir` fixtures written before the run, the real menu action triggered and the form's
   Run button clicked synchronously, then file-existence assertions. No sleeps, timers, waits or
   injected timestamps are used or needed. One ordering hazard was found and removed: a refused-save
   form from an earlier GUI test can stay open, so the new GUI test hides any stale visible
   `CommandForm` before triggering its own menu (observed once, log `28`; fixed and re-proven by
   logs `32`/`33`/`37`).
3. *Fix at the cause and complete: every caller and sibling checked.* The doubling happened in
   `targetPath`, the single function all routes share (its only caller is `saveClip`). Callers/
   siblings checked: the launcher-cell menu prefill (`src/gui/SessionGridMenus.cpp:223-227`), the
   arrangement-clip menu prefill (`src/gui/LibraryCommandMenus.cpp:300-301`), the cell default
   name (`cellEntryName`, `src/core/ControlCommandsLibraryClips.cpp:371-376` — its source-file
   fallback already strips via `completeBaseName`, now consistent for the slot-name case too),
   the clip default name (same file, `resolveSaveSubject`), explicit socket `name`, and the MIDI
   sibling (`.mid` tested in `LibraryBrowserTest`). Case-insensitive `.WAV`/`.MID` covered in both
   test files; mismatched-extension and plain names keep prior behaviour (covered by pre-existing
   tests in both files, still passing).
4. *No collateral damage.* No format, schema or limit changed: no project or library-data format
   is touched, previously saved files are untouched, no new check was added (so nothing can reject
   a legitimate caller), and names without the extension produce byte-identical paths to before.
   Only names already ending in the entry's extension change result — from `x.wav.wav` to `x.wav`,
   which is the bug. The whole `SessionLibrarySaveTest` + `LibraryBrowserTest` suites and the
   socket-level `ControlSessionLibrarySave` pass (logs `37`/`38`); all feature gates pass
   (log `39`).
5. *ALREADY-FIXED / FALSE-POSITIVE evidence.* Not applicable — verdict is FIXED (REAL): the buggy
   unconditional append was at `src/core/ControlCommandsLibraryClips.cpp:233` before the fix and is
   reproduced by the RED runs above.
6. *Sibling commands in the changed command file.* The only product file changed,
   `src/core/ControlCommandsLibraryClips.cpp`, registers exactly one command,
   `browser.save_clip` (`registerLibraryClipCommands`, line 536; verified by scanning the file —
   the only `browser.*` id in it). None of `browser.browse`, `browser.categories`,
   `browser.category.clear`, `browser.category.set`, `browser.collection_remove`,
   `browser.collection_run`, `browser.collection_save`, `browser.collections`, `browser.history`,
   `browser.history_go`, `browser.index_query`, `browser.index_status`, `browser.load`,
   `browser.peaks`, `browser.peaks_start` is defined in or uses this file's `targetPath`/
   `libraryFileName`: they neither construct a library-entry path nor call `browser.save_clip`,
   so they are unaffected. `browser.save_clip` itself stays consistent for both its subjects
   (arrangement clip and launcher cell) because both now go through `libraryFileName`.
- GUI harness/screenshot: no file under `src/gui` was changed — the fix is in
  `src/core/ControlCommandsLibraryClips.cpp` only, so no GUI-harness screenshot is required by the
  manifest rule for `src/gui` changes. The changed *entry point* is nevertheless driven in use by
  the regression test itself (real `QMenu`, real `CommandForm`, its own Run button) in
  `SessionLibrarySaveTest::aCellNameThatAlreadyEndsInWavIsNotDoubled`, and the socket-level
  `ControlSessionLibrarySave` test drives the same command in the real `zene` binary (log `38`).
- Realtime/undo/commands: the handler runs on the control thread; no allocation, lock, log or wait
  was added anywhere (`libraryFileName` is a pure string check on the control thread), no control
  command was added, and the save remains one undo step (existing undo/redo assertions in both
  test files still pass, logs `37`/`38`).

## Other findings

- None.
