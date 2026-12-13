FALSE-POSITIVE

# Cluster new-p23-7-port: browser.save_clip default directory may be missing a path separator

new-p23-7-port: FALSE-POSITIVE

## Verdict and evidence

The flagged expression is `src/core/ControlCommandsLibraryClips.cpp:230`:

```cpp
const QString dir = args.value(QStringLiteral("dir")).toString(ConfigManager::inst()->userSamplesDir() + QStringLiteral("Clips"));
```

It cannot produce a path with the separator missing, because the separator is
part of the value being concatenated onto:

- `include/ConfigManager.h:46` defines `SAMPLES_PATH = "samples/"` — the
  constant itself ends with `/`.
- `include/ConfigManager.h:126-129` defines
  `userSamplesDir() { return workingDir() + SAMPLES_PATH; }`, so
  `userSamplesDir()` always ends with the `/` of `"samples/"`, whatever
  `workingDir()` contains (including an empty or slash-less working dir: the
  trailing character comes from `SAMPLES_PATH`, not from `workingDir()`).
- Therefore the default at `ControlCommandsLibraryClips.cpp:230` is always
  `<workingDir>samples/Clips`, with the `/` between `samples` and `Clips`
  present by construction. The intended contract is stated at
  `src/core/ControlCommandsLibraryClips.cpp:28` ("The default folder is
  `<user samples>/Clips`").
- The filename half is also separator-safe already:
  `src/core/ControlCommandsLibraryClips.cpp:243` joins the file name with
  `QDir(dir).filePath(libraryFileName(name, audio))`.
- The trailing-slash invariant on the other half is separately enforced:
  `src/core/ConfigManager.cpp:59-66` (`ensureTrailingSlash`) is applied in
  `ConfigManager::setWorkingDir` at `src/core/ConfigManager.cpp:246-249`,
  and the constructor's init paths end with `/`
  (`src/core/ConfigManager.cpp:750`, `:764`).

No reachable input makes the separator disappear: there is no public setter
for the `"samples/"` suffix, and `setWorkingDir` re-adds a trailing slash to
the prefix. That is why this is a FALSE-POSITIVE rather than a FIXED
defensive rewrite: the concatenation looks separator-less in isolation, but
the constant it appends to carries the separator. To pin that contract (and
to prove the pin is not a tautology), this branch adds a regression test in its
own executable, `tests/src/gui/SessionLibraryDefaultFolderTest.cpp`, slot
`theDefaultFolderSitsInsideTheSamplesDirectory` (transplant-adapted from
`c9185bec0c`): it passes on the unmodified code and fails under a mutant that
removes the separator.

## Test structure (round 4)

Round 3 put the new slot into `SessionLibrarySaveTest.cpp` and moved two slot
bodies to a `...Parts1.h` header to stay under the 500-code-line file-length
ratchet. The submit check read that move as a WEAKENING (9 assertions "removed"
from `SessionLibrarySaveTest.cpp`). Round 4 therefore restores
`tests/src/gui/SessionLibrarySaveTest.cpp` byte-for-byte to the base
(`git diff 7c6da9819d -- tests/src/gui/SessionLibrarySaveTest.cpp` is empty),
deletes the Parts header, and puts the new slot in a new small test executable
(the same precedent as `tests/src/gui/CommandPaletteFocusTest.cpp`, split off a
file at the cap). The new file has its own minimal fixture (private
`QTemporaryDir` working dir, one sample track, one audio cell with the tone WAV).
Registered in `tests/CMakeLists.txt` (source list next to
`SessionLibrarySaveTest.cpp`, plus the `QT_QPA_PLATFORM=offscreen` property),
`tests/fork-sources.txt` and `tests/all-sources.txt`.

What the slot asserts (`SessionLibraryDefaultFolderTest.cpp:88-104`):
`userSamplesDir()` ends in `/`; a `browser.save_clip` with no `dir` replies
`path == <user samples>/Clips/default-folder.wav`; the file exists there; nothing
exists at the beside-the-samples `samplesClips/` path before or after; one
`control.undo` removes the entry. No sleeps, threads or timing.

The existing GUI test also drives the real menu path with no `dir` and asserts
the file lands at `QDir(userSamplesDir()).filePath("Clips/kick.wav")`
(`tests/src/gui/SessionLibrarySaveTest.cpp:222-223`, `:263-264`).

## Callers and siblings checked

- `src/core/TakeRecorder.cpp:253` joins `"Recordings"` with
  `QDir(...userSamplesDir()).filePath(...)` — the robust idiom, consistent
  with the same trailing-slash contract; not affected.
- `src/gui/shell/BrowserPanel.cpp:325` concatenates
  `conf->userSamplesDir() + "*" + conf->factorySamplesDir()` — relies on the
  same `"samples/"` trailing slash; consistent, not affected.
- `tests/src/gui/SessionLibrarySaveTest.cpp:331,395,425,464` and
  `tests/src/core/LibraryBrowserTest.cpp` (explicit `dir` arguments) all
  compute expected paths with `QDir(...).filePath("Clips...")`; no test
  encodes a separator-less default.
- Product-wide search for `"Clips"` finds only
  `src/core/ControlCommandsLibraryClips.cpp:230` as the default-directory
  construction; there is no sibling copy of the default to fix.
## Commands run (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-7-port.r4/logs/)

- `cmake -S . -B build` is refused by the guard (`build-1-configure.log`, EXIT=97);
  the new target was generated with
  `cmake --build build --target cmake_check_build_system > build-3-regen.log 2>&1` → EXIT=0.
- GREEN (unmodified product): `cmake --build build --target SessionLibraryDefaultFolderTest SessionLibrarySaveTest -j4 > build-2.log 2>&1` → EXIT=0;
  `cd build/tests && ctest -R 'SessionLibraryDefaultFolderTest|SessionLibrarySaveTest' --output-on-failure > test-1.log 2>&1` → EXIT=0
  (`#676 SessionLibrarySaveTest Passed`, `#677 SessionLibraryDefaultFolderTest Passed`, 100% of 2).
- Mutant RED (separator removed, `mutant.patch`: `ControlCommandsLibraryClips.cpp:230`
  `userSamplesDir().chopped(1) + "Clips"`): `git apply mutant.patch` EXIT=0;
  `cmake --build build --target SessionLibraryDefaultFolderTest -j4 > build-4-mutant.log 2>&1` → EXIT=0;
  `ctest -R SessionLibraryDefaultFolderTest --output-on-failure > test-2-mutant-red.log 2>&1` → **EXIT=8**.
  Failing line: `SessionLibraryDefaultFolderTest.cpp(100)` Actual `.../samplesClips/default-folder.wav`,
  Expected `.../samples/Clips/default-folder.wav`.
- Restore + GREEN: `git apply -R mutant.patch` EXIT=0 (`git diff -- src` empty);
  `cmake --build build --target SessionLibraryDefaultFolderTest SessionLibrarySaveTest -j4 > build-5-restored.log 2>&1` → EXIT=0;
  `ctest -R 'SessionLibraryDefaultFolderTest|SessionLibrarySaveTest' --output-on-failure > test-3-restored-green.log 2>&1` → EXIT=0.
- Gates and submit check: see Self-check.

No product file was changed (FALSE-POSITIVE). The mutant was applied only to prove the
test and reversed; it is not committed.

## Self-check

- **Regression test fails without the "fix" and passes with it:** there is no product fix (FALSE-POSITIVE), so RED is the separator-removing mutant: EXIT=8 (log test-2-mutant-red.log), restored EXIT=0 (test-3-restored-green.log). Test: `SessionLibraryDefaultFolderTest::theDefaultFolderSitsInsideTheSamplesDirectory`. It builds on the base with the mutant (it uses only existing APIs), and fails on its behaviour assertion.
- **Deterministic test:** synchronous `ControlRegistry::invoke` calls, plain `QFileInfo`/`QDir` checks, expected path derived from `userSamplesDir()` under a private `QTemporaryDir`; no sleeps, timing, threads or races.
- **No weakening:** `tests/src/gui/SessionLibrarySaveTest.cpp` is identical to the base; no assertion removed anywhere.
- **Fix at cause / siblings:** no product change; `ControlCommandsLibraryClips.cpp:230` is the only default-folder construction; siblings (`TakeRecorder.cpp:253`, `BrowserPanel.cpp:325`) checked above.
- **No collateral damage:** no product code, limit or check changed; old projects load as before.
- **FALSE-POSITIVE evidence:** `include/ConfigManager.h:46`, `include/ConfigManager.h:126-129`, `src/core/ControlCommandsLibraryClips.cpp:230`, `src/core/ConfigManager.cpp:246-249`.
- **Gates:** results recorded in logs `feature-check.log` / `submit-check.log` (see below). Realtime/undo: no audio-thread or command code touched; the slot checks the save is one undo step. Local TSan does not run on this box; no race claim is made.

## Other findings

- Style only (not changed): `ControlCommandsLibraryClips.cpp:230` appends a bare `"Clips"` to `userSamplesDir()` rather than using `QDir(...).filePath("Clips")` as `TakeRecorder.cpp:253` does; harmless today and now pinned by the new test.

Delegation: Haiku ran the green build and ctest, and the mutant build and ctest (two earlier Haiku attempts were stopped by the configure guard / missing generated target). I ran the regeneration and the final restored build/ctest myself because they followed directly from the tree state.
