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

At the cause, in the one place every route shares (`targetPath`,
`src/core/ControlCommandsLibraryClips.cpp:233-237`, sole caller `saveClip` in the same file): a
name that already ends in the entry's extension (case-insensitive) is kept exactly; any other name
gains the single extension as before. This covers the launcher cell, the arrangement clip, the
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
form of the tests is logs `01`/`02` below, the compacted final form is logs `12`-`17`.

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
| 4b revert product fix | `git diff -- src/core/ControlCommandsLibraryClips.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b build without fix | `cmake --build build --target SessionLibrarySaveTest LibraryBrowserTest -j4 > logs/14-build-without-fix2.log 2>&1` | 0 |
| 4b test without fix | `ctest -R '^(SessionLibrarySaveTest\|LibraryBrowserTest)$' --output-on-failure > logs/15-test-without-fix2.log 2>&1` | 8 (FAIL `aMidiClipIsSavedIntoTheLibrary` compared values; FAIL `aCellNameThatAlreadyEndsInWavIsNotDoubled` `'QFileInfo::exists(saved)' returned FALSE. (.../Clips/Seed Intro kick.wav)`) |
| 4b restore fix | `git apply logs/fix.patch` | 0 |
| 4b build with fix | `cmake --build build --target zene SessionLibrarySaveTest LibraryBrowserTest -j4 > logs/16-build-final2.log 2>&1` | 0 |
| 4b test with fix | `ctest -R '^(SessionLibrarySaveTest\|LibraryBrowserTest)$' --output-on-failure > logs/17-test-final2.log 2>&1` | 0 |
| socket-level family (final) | `ctest -R '^ControlSessionLibrarySave$' --output-on-failure > logs/18-test-control-session-library-save2.log 2>&1` | 0 |
| feature-check (final) | `python3 feature_check.py <worktree> > logs/19-feature-check2.log 2>&1` | 0 (all 8 rows PASS, RESULT: PASS) |

## Self-check

- GUI harness/screenshot: no file under `src/gui` was changed — the fix is in
  `src/core/ControlCommandsLibraryClips.cpp` only. The changed *entry point* is the launcher cell's
  "Save to Library..." menu, which the regression test drives itself (real `QMenu`, real
  `CommandForm`, its own Run button) in `SessionLibrarySaveTest::aCellNameThatAlreadyEndsInWavIsNotDoubled`.
- Realtime/undo/commands: the handler runs on the control thread; no allocation, lock, log or wait
  was added anywhere, no control command was added, and the save remains one undo step (existing
  undo/redo assertions in both test files still pass, logs `17`/`18`).
- Collateral: names without the extension produce byte-identical paths to before; mismatched
  extensions still gain the entry extension; old projects and previously saved library files are
  untouched (no format change).

## Other findings

- None.
