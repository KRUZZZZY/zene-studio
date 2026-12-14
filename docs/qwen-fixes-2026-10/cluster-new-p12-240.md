FALSE-POSITIVE

# cluster new-p12-240 — "Relative audio paths may be checked and loaded from different locations"

Finding (bug 13): `src/core/SessionAudioCells.cpp:144` (historical): the existence check uses
`PathUtil::toAbsolute(source)` but the load passes the unmodified `source` to `SampleBuffer::fromFile()`,
so a project-relative source could pass the check and then fail to load.

## Verdict: FALSE-POSITIVE — both sides resolve through the same function

- `src/core/SessionAudioCells.cpp:201` — `if (!QFileInfo::exists(PathUtil::toAbsolute(source))) { return nullptr; }`
- `src/core/SessionAudioCells.cpp:202` — `... atEngineRate(SampleBuffer::fromFile(source))`
- `src/core/SampleBuffer.cpp:115` — `const auto absolutePath = PathUtil::toAbsolute(filePath);`
- `src/core/SampleBuffer.cpp:118` — `auto result = SampleDecoder::decode(absolutePath);`

`SampleBuffer::fromFile()` resolves its argument with the very same `PathUtil::toAbsolute()` before it
decodes anything, so the check and the load name one location. The finding's premise — "loading may fail
if `fromFile()` does not resolve project-relative paths itself" — is false for this code: the resolution
is not the caller's job, it is `fromFile()`'s contract. `git log -S 'PathUtil::toAbsolute(filePath)' --
src/core/SampleBuffer.cpp` returns one commit, `ed0f288c8a` ("Remove `SampleLoader` (#8186)", upstream
2026-01-04), and `git blame` puts `src/core/SampleBuffer.cpp:118` on that commit: inherited upstream
behaviour, not something this branch re-routed.

Both storage forms a cell can hold resolve identically on both sides:

- `local:clip.wav` — `Base::LocalDir` = `QFileInfo(song->projectFileName()).path()` (`src/core/PathUtil.cpp:49-57`),
  so both the check and the decode open `<project>/clip.wav`.
- `clip.wav` (no prefix) — `Base::Absolute` has no location, so `toAbsolute()` resolves it against the
  working directory (`src/core/PathUtil.cpp:186-190`, and its contract is asserted in
  `tests/src/core/RelativePathsTest.cpp:69-87`). Correcting *that* would change `toAbsolute()`'s
  documented contract, not this caller, and it is outside this finding.

## Reproduction attempt (I tried to make the reported failure happen)

Diagnostic test in `tests/src/core/SessionAudioCellPlaybackTest.cpp` (temporary, removed again — see
below): write `relative.wav` into a temp dir, tell the `Song` its project lives there
(`Song::noteProjectSaved`, the public seam; `setProjectFileName` is private, `include/Song.h:855`), set the
cell's source to `local:relative.wav`, assert `QFileInfo::exists(PathUtil::toAbsolute(source))` is true and
`QFileInfo::exists(source)` is false (the finding's "when": finds it relative to the project, not the
working directory), then call `sessionaudio::prepare()` and compare the loaded frames.

| run | command | exit | result |
|---|---|---|---|
| `build-1.log` | `cmake --build build --target SessionAudioCellPlaybackTest -j4` | **2** | my first diagnostic used the private `setProjectFileName`; moved to `noteProjectSaved` |
| `build-2.log` | same build | **0** | |
| `test-1.log` | `ctest -R SessionAudioCellPlaybackTest --output-on-failure` (from `build/tests`) | **0** | 1/1 Passed |
| `test-2.log` | `./SessionAudioCellPlaybackTest aProjectRelativeSourceResolvesToTheSameFileForTheCheckAndTheLoad` | **0** | `PASS` — the project-relative source loads, frames match |
| `build-3.log` | build after simulating the bug: `fromFile(QFileInfo(source).absoluteFilePath())` | **0** | |
| `test-3.log` | the diagnostic again | **1** | `FAIL! ... 'p.clip != nullptr' returned FALSE. (the existence check passed but the load failed)` — the warning shows it opened `build/tests/local:relative.wav` |
| `build-4.log` | build after reverting the simulation | **0** | `git diff --stat -- src include plugins` empty |
| `test-4.log` | the diagnostic again | **0** | `PASS` |
| `build-5.log` | build after removing the diagnostic (`git checkout -- tests/src/core/SessionAudioCellPlaybackTest.cpp`, exit 0) | **0** | |
| `test-5.log` | `ctest -R SessionAudioCellPlaybackTest --output-on-failure` | **0** | 1/1 Passed on the unmodified tree |
| `gate-1.log` | `python3 …/feature_check.py <worktree>` | **0** | `RESULT: PASS` (8 PASS, complexity/file-length: "no new item in your files") |

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-240.r1/logs/`.

So the reported failure mode is real *as a shape* — run 3 fails exactly as the finding describes — but the
product does not have it: run 2 and run 4, on the real code, load the project-relative clip and match the
frames. There is no product change to make, and a "fix" that passed `PathUtil::toAbsolute(source)` into
`fromFile()` would be a no-op (an already-absolute path is returned unchanged,
`src/core/PathUtil.cpp:174-181`), so it could not be proven by a red test. I did not fake one.

The diagnostic was reverted before the commit (the finding needs no guard: it cannot fail on this code);
`git status` is clean and this report is the only change.

## Self-check

- **A test that FAILS with the product change reverted and PASSES with it.** Not applicable to a
  FALSE-POSITIVE: there is no product change, and DoD item 1 allows a not-real verdict to rest on the code
  it cites. The nearest thing I ran, and what it shows: run 3 above is a *simulated* split-brain (load
  resolving against the working directory) — the diagnostic goes red with the finding's own symptom
  (exit 1), and runs 2 and 4 are green on the real code (exit 0). Reverted in both directions, product
  tree byte-identical to HEAD (`git diff --stat` empty).
- **The test is deterministic.** It used no clock, sleep or thread: one temp directory, one fixed clip of
  600 frames, one `noteProjectSaved(<tmp>/project.mmp)` seam, the engine rate read from
  `Engine::audioEngine()->outputSampleRate()`, and a direct `sessionaudio::prepare()` call — the same
  injection style as `cachedClipsRebuildWhenEngineRateChanges` in that file.
- **Cause and completeness.** No edit, so nothing to keep consistent; I checked every caller of the pair
  anyway. `SampleBuffer::fromFile` is the single decode entry point for audio cells
  (`src/core/SessionAudioCells.cpp:202`), and the existence check at `:201` guards only the warning box a
  launch would otherwise raise (`fromFile` itself returns `emptyBuffer()` for a missing file). Sibling
  `sessionaudio::variant()` keys on the same `source` string (`src/core/SessionAudioCells.cpp:213-226`) and never re-resolves a path,
  so the cache key, the check and the load agree for both `local:` and bare-relative sources.
- **No collateral damage.** No file under `src/`, `include/` or `plugins/` differs from HEAD; projects and
  saved data load exactly as before, and no limit or check was added. The gate table is green
  (`gate-1.log`, exit 0).
- **FALSE-POSITIVE evidence (code:line).** `src/core/SampleBuffer.cpp:115` resolves with
  `PathUtil::toAbsolute()`, `:118` decodes that resolved path; `src/core/SessionAudioCells.cpp:201-202`
  therefore checks and loads one location. History: `ed0f288c8a` (upstream), `git blame` on `:118`.

## Other findings

- `PathUtil::toAbsolute()` resolves an *unprefixed* relative path against the process working directory
  (`src/core/PathUtil.cpp:186-190`; the contract `RelativePathsTest.cpp:69-87` asserts). An audio cell that
  stored a bare `clip.wav` therefore depends on where the process was started — same on both sides of this
  finding, so not this bug, but a fragility worth a separate finding if a project can hold such a source.
- `src/core/SessionAudioCells.cpp:201` resolves the path with `toAbsolute()` and `fromFile()` resolves it
  again on the next line. Harmless (off the audio thread, once per clip load) and it keeps the silence at a
  launch, but it is a duplicate resolution.
