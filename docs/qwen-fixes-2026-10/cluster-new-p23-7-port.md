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
the prefix. A regression test through the public `browser.save_clip` command
therefore cannot fail on the unmodified code — which the existing test suite
already demonstrates (next section). That is why this is a FALSE-POSITIVE
rather than a FIXED defensive rewrite: the concatenation looks separator-less
in isolation, but the constant it appends to carries the separator.

## Empirical reproduction attempt (unmodified code)

The existing GUI test drives the real menu path with no `dir` argument, so
`targetPath`'s default is exercised, and asserts the saved file is at
`QDir(userSamplesDir()).filePath("Clips/kick.wav")`
(`tests/src/gui/SessionLibrarySaveTest.cpp:222-223`, again `:263-264`), and
that `browser.query` with `root=samples` lists it (`:224-229`). If the
separator were missing, the file would land in a sibling `samplesClips`
directory and both assertions would fail. The test passes on the unmodified
branch (see Commands), confirming the separator is present in practice.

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

- `cmake --build build --target SessionLibrarySaveTest -j4 > .../logs/02-build-SessionLibrarySaveTest.log 2>&1; echo EXIT=$?`
  — first attempt hit the 120 s shell timeout and was terminated mid-compile
  (log 02, `Terminated`); rerun with a 45-minute timeout:
  `cmake --build build --target SessionLibrarySaveTest -j4 > .../logs/03-build-SessionLibrarySaveTest.log 2>&1; echo EXIT=$?` → EXIT=0.
- `cd build/tests && ctest -R SessionLibrarySaveTest --output-on-failure > .../logs/04-test-SessionLibrarySaveTest.log 2>&1; echo EXIT=$?` → EXIT=0
  (`1/1 Test #676: SessionLibrarySaveTest ........... Passed 2.39 sec`).
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-7-port > .../logs/05-feature-check.log 2>&1; echo EXIT=$?` → EXIT=0
  (`RESULT: PASS`, all 8 gates PASS; run before the report was added, with
  0 changed files).
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-7-port new-p23-7-port > .../logs/06-submit-check-precommit.log 2>&1; echo EXIT=$?` → EXIT=1
  (pre-commit: missing report/commits FAILs expected; `gates PASS`).
  Final submit check after committing this report is logged in
  `.../logs/07-submit-check.log` (see Self-check).

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-7-port.r2/logs/`
(logs 01 ctest listing, 02 terminated build, 03 build, 04 test, 05 gates,
06 pre-commit submit check, 07 final submit check).

No product, test or list file was changed; this report is the only diff.

## Self-check

- **Regression test FAILS with the product change reverted and PASSES with it:** Not applicable — the verdict is FALSE-POSITIVE and no product code changed, so there is no fix to revert. The nearest empirical check (existing `SessionLibrarySaveTest`, default-dir assertions at `tests/src/gui/SessionLibrarySaveTest.cpp:222-223`) passes on the unmodified code (EXIT=0, log 04), which is exactly the evidence that no separator is missing in practice. A RED test is impossible through the public command because the trailing slash is guaranteed by `SAMPLES_PATH` for every input (see verdict section).
- **Deterministic test:** No test was added. The evidence is input-independent string construction (`ConfigManager.h:46` + `:126-129` → `ControlCommandsLibraryClips.cpp:230`); no wall-clock timing, sleeps or races are involved. The existing `SessionLibrarySaveTest` run is deterministic (fixed fixture WAV, offscreen Qt).
- **Fix at the cause and complete; every caller and sibling checked:** Nothing was changed. Every caller/sibling of the flagged concatenation was checked and is consistent with the same trailing-slash contract: `src/core/TakeRecorder.cpp:253`, `src/gui/shell/BrowserPanel.cpp:325`, and the test expectations listed above. The only default-directory construction in product code is `ControlCommandsLibraryClips.cpp:230`.
- **No collateral damage:** No code changed, so old projects and saved data load exactly as before; no new limit or check was added.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** `include/ConfigManager.h:46` (`SAMPLES_PATH = "samples/"`), `include/ConfigManager.h:126-129` (`userSamplesDir() = workingDir() + SAMPLES_PATH`), and `src/core/ControlCommandsLibraryClips.cpp:230` (the flagged concatenation) together prove the separator between `samples` and `Clips` is always present. Reinforced by `src/core/ConfigManager.cpp:246-249` (`setWorkingDir` trailing-slash enforcement) and the passing default-dir assertions in `tests/src/gui/SessionLibrarySaveTest.cpp:222-223`.
- **Gates:** `feature_check.py` EXIT=0 before the report (log 05); the final `submit_check.py` runs it again internally and its result is recorded in log 07. Realtime/undo: no audio-thread, undo or control-command code was touched (diff is this report only), so those constraints are unaffected; Local TSan does not run on this box and no race claim is made.

## Other findings

- Style only (not a defect, not changed here): `src/core/ControlCommandsLibraryClips.cpp:230` is the one product site that appends a bare `"Clips"` to `userSamplesDir()` instead of using the `QDir(...).filePath("Clips")` idiom used at `src/core/TakeRecorder.cpp:253`. Rewriting it that way would make the invariant local to the call site, but it would change no observable behaviour and no deterministic regression test can fail without it, so it does not belong in a bug-fix commit. A future cleanup could adopt it alongside any other change to `targetPath`.
