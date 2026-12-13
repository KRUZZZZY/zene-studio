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
to prove the pin is not a tautology), this round adds the slot
`theDefaultFolderSitsInsideTheSamplesDirectory`
(`tests/src/gui/SessionLibrarySaveTest.cpp:580-599`, transplant-adapted from
`c9185bec0c`): it passes on the unmodified code and fails under a mutant that
removes the separator (see Self-check).

## Empirical reproduction attempt (unmodified code)

The existing GUI test drives the real menu path with no `dir` argument, so
`targetPath`'s default is exercised, and asserts the saved file is at
`QDir(userSamplesDir()).filePath("Clips/kick.wav")`
(`tests/src/gui/SessionLibrarySaveTest.cpp:222-223`, again `:263-264`), and
that `browser.query` with `root=samples` lists it (`:224-229`). If the
separator were missing, the file would land in a sibling `samplesClips`
directory and both assertions would fail. The test passes on the unmodified
branch (see Commands), confirming the separator is present in practice.

The new slot `theDefaultFolderSitsInsideTheSamplesDirectory`
(`tests/src/gui/SessionLibrarySaveTest.cpp:580-599`) states the same contract
directly for a save with no `dir`: `userSamplesDir()` ends in `/` (`:583`),
the reply's `path` is exactly `<user samples>/Clips/default-folder.wav`
(`:594`), nothing appears at the beside-the-samples `samplesClips/` path
before or after (`:589`, `:596`), and one undo removes the entry (`:597-598`).
It drives the command through the file's existing `run()` helper and fixture
(`setSource`, `m_tone`); no product code changed.

## Callers and siblings checked

- `src/core/TakeRecorder.cpp:253` joins `"Recordings"` with
  `QDir(...userSamplesDir()).filePath(...)` — the robust idiom, consistent
  with the same trailing-slash contract; not affected.
- `src/gui/shell/BrowserPanel.cpp:325` concatenates
  `conf->userSamplesDir() + "*" + conf->factorySamplesDir()` — relies on the
  same `"samples/"` trailing slash; consistent, not affected.
- `tests/src/gui/SessionLibrarySaveTest.cpp:331,395,425,464,565` and
  `tests/src/core/LibraryBrowserTest.cpp` (explicit `dir` arguments) all
  compute expected paths with `QDir(...).filePath("Clips...")`; no test
  encodes a separator-less default.
- Product-wide search for `"Clips"` finds only
  `src/core/ControlCommandsLibraryClips.cpp:230` as the default-directory
  construction; there is no sibling copy of the default to fix.

## Commands run (EXIT codes from this session, logs in the run log folder)

Round 3 (r3) logs, all under
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-7-port.r3/logs/`:

- `git show c9185bec0c -- tests/src/gui/SessionLibrarySaveTest.cpp > .../logs/01-slot-from-c9185bec0c.diff` → EXIT=0
  (source of the transplanted slot; report source in log 02).
- GREEN (unmodified product, new slot): `cmake --build build --target SessionLibrarySaveTest -j4 > .../logs/03-build-green.log 2>&1; echo EXIT=$?` → EXIT=0;
  `cd build/tests && ctest -R SessionLibrarySaveTest --output-on-failure > .../logs/04-test-green.log 2>&1; echo EXIT=$?` → EXIT=0
  (`1/1 Test #676: SessionLibrarySaveTest ........... Passed 3.97 sec`).
- Mutant-RED (separator removed to simulate the hypothesised defect):
  `git diff -- src/core/ControlCommandsLibraryClips.cpp > .../logs/mutant.patch` → EXIT=0
  (patch: `:230` `userSamplesDir().chopped(1) + "Clips"`);
  `cmake --build build --target SessionLibrarySaveTest -j4 > .../logs/05-build-mutant.log 2>&1; echo EXIT=$?` → EXIT=0;
  `cd build/tests && ctest -R SessionLibrarySaveTest --output-on-failure > .../logs/06-test-mutant-red.log 2>&1; echo EXIT=$?` → **EXIT=8**.
  The new slot fails at `SessionLibrarySaveTest.cpp:594` with actual
  `.../samplesClips/default-folder.wav` vs expected
  `.../samples/Clips/default-folder.wav` (log 06, lines 85-88); six other
  default-dir slots fail too (Totals: 5 passed, 7 failed).
- Restore + GREEN: `git apply -R .../logs/mutant.patch` → EXIT=0 (resulting
  `git diff -- src/core/ControlCommandsLibraryClips.cpp` empty);
  `cmake --build build --target SessionLibrarySaveTest -j4 > .../logs/07-build-restored.log 2>&1; echo EXIT=$?` → EXIT=0;
  `cd build/tests && ctest -R SessionLibrarySaveTest --output-on-failure > .../logs/08-test-restored-green.log 2>&1; echo EXIT=$?` → EXIT=0.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-7-port > .../logs/09-feature-check.log 2>&1; echo EXIT=$?` → EXIT=0
  (`RESULT: PASS`, all 8 gates PASS, with the changed test file).
- Final submit check after committing this update is logged in
  `.../logs/10-submit-check.log` (see Self-check).

Round 2 evidence (r2 logs 03-07) is superseded by the r3 runs above except
for the code-line chain, which is unchanged on this base.

No product or list file was changed. The only code change is the one added
test slot in `tests/src/gui/SessionLibrarySaveTest.cpp` (already registered
at `tests/CMakeLists.txt:1852` and `tests/fork-sources.txt:3981`, so no
registration change was needed), plus this report update. The mutant patch
was applied only to prove the slot, then reversed and never committed.

## Self-check

- **Regression test FAILS with the product change reverted and PASSES with it:** There is no product fix to revert (FALSE-POSITIVE, no product change), so the RED run is the mutant that reproduces the hypothesised defect: patching `ControlCommandsLibraryClips.cpp:230` to `userSamplesDir().chopped(1) + "Clips"` (`mutant.patch`, generated EXIT=0), rebuild EXIT=0 (log 05), then `ctest -R SessionLibrarySaveTest` → **EXIT=8** (log 06; new slot fails at `SessionLibrarySaveTest.cpp:594`, actual `.../samplesClips/default-folder.wav`). Restoring with `git apply -R mutant.patch` EXIT=0, rebuild EXIT=0 (log 07), same ctest → **EXIT=0** (log 08; also EXIT=0 before the mutant, log 04). The slot is `theDefaultFolderSitsInsideTheSamplesDirectory` in `tests/src/gui/SessionLibrarySaveTest.cpp:580-599`.
- **Deterministic test:** The new slot is a synchronous sequence through the file's existing `run()` helper (`ControlRegistry::invoke`), `setSource(0, 0, m_tone)` and plain `QFileInfo`/`QDir` checks, ending in one `control.undo`; the expected path is derived from `ConfigManager::inst()->userSamplesDir()` under the fixture's private `QTemporaryDir`, never hard-coded. No wall-clock timing, sleeps, threads or races.
- **Fix at the cause and complete; every caller and sibling checked:** No product code changed, so no caller moved. The flagged subject was checked end to end: `ControlCommandsLibraryClips.cpp:230` is the only default-directory construction in product code, and every caller/sibling is consistent with the same trailing-slash contract: `src/core/TakeRecorder.cpp:253` (`QDir(...).filePath("Recordings")`), `src/gui/shell/BrowserPanel.cpp:325` (`userSamplesDir() + "*"`), and the test expectations listed above.
- **No collateral damage:** No product code, limit or check changed, so old projects and saved data load exactly as before and nothing can be newly rejected. The only code edit is the added test slot; the whole `SessionLibrarySaveTest` binary passes on the restored code (log 08, EXIT=0).
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** `include/ConfigManager.h:46` (`SAMPLES_PATH = "samples/"`), `include/ConfigManager.h:126-129` (`userSamplesDir() = workingDir() + SAMPLES_PATH`), and `src/core/ControlCommandsLibraryClips.cpp:230` (the flagged concatenation) together prove the separator between `samples` and `Clips` is always present. Reinforced by `src/core/ConfigManager.cpp:246-249` (`setWorkingDir` trailing-slash enforcement), the passing default-dir assertions in `tests/src/gui/SessionLibrarySaveTest.cpp:222-223`, and the new slot at `:580-599` (passes unmodified, fails under the separator-removing mutant, logs 04/06/08).
- **Gates:** `feature_check.py` EXIT=0 with the changed test file (log 09, RESULT: PASS); the final `submit_check.py` runs it again internally and its result is recorded in log 10. Realtime/undo: no audio-thread or control-command code was touched (test-only change; the slot itself checks that the save is one undo step), so those constraints are unaffected; Local TSan does not run on this box and no race claim is made.

## Other findings

- Style only (not a defect, not changed here): `src/core/ControlCommandsLibraryClips.cpp:230` is the one product site that appends a bare `"Clips"` to `userSamplesDir()` instead of using the `QDir(...).filePath("Clips")` idiom used at `src/core/TakeRecorder.cpp:253`. Rewriting it that way would make the invariant local to the call site, but it would change no observable behaviour on this base (the new slot at `SessionLibrarySaveTest.cpp:580-599` now pins the contract and fails under a separator-removing mutant), so it does not belong in this no-product-change verdict. A future cleanup could adopt it alongside any other change to `targetPath`.
