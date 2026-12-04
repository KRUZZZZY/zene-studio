FALSE-POSITIVE

# Cluster new-p17-28: "Temporary stem snapshots may break relative media paths"

Finding (BUG 14, confidence low): `render.stems` serialises the session to
`QDir::tempPath()/zene-stems-<pid>-<ms>.mmp` (`src/core/ControlCommandsRenderStems.cpp:392-395`)
and the `exportstems` child opens that copy. The claim is that media paths stored relative to the
ORIGINAL project's directory would then resolve against the temporary directory in the child.

## Verdict: FALSE-POSITIVE

The snapshot is written from the in-memory model, and no media path in that model is ever
relative to the project's directory. Only the `local:` prefix (PathUtil `Base::LocalDir`) depends
on where the project file sits. The load path turns every `local:` reference into an absolute or
config-based path before the document is saved again, so the snapshot carries no `local:`
reference to break.

### Evidence (file:line, read this session)

1. `local:` is the only base tied to the project file's location. It resolves through
   `QFileInfo(Engine::getSong()->projectFileName()).path()` (`src/core/PathUtil.cpp:49-60`). Every other
   base comes from ConfigManager (`src/core/PathUtil.cpp:16-48`). An unprefixed legacy relative path
   resolves against the user/factory/VST bases, or else against the process working directory
   (`src/core/PathUtil.cpp:139-187`, `toAbsolute`). The child inherits that working directory, because
   `QProcess` is started without `setWorkingDirectory` (`src/core/ControlCommandsRenderStems.cpp:191-194`).
2. During a load, the project's file name is set before any content loads
   (`Song::loadProject`, `src/core/Song.cpp:2095-2096`), so a stored `local:x` resolves against the
   real project directory.
3. Each media owner stores the path through `PathUtil::toShortestRelative(path)` with the default
   `allowLocal = false`, which skips `Base::LocalDir` (`src/core/PathUtil.cpp:208-231`, line 222). The
   result is therefore absolute or config-based, never `local:`:
   - Sample clips and every `Sample` user: `SampleBuffer::fromFile`, `src/core/SampleBuffer.cpp:115-116`.
     The saved `src` is `sampleFile()` (`src/core/SampleClip.cpp:1064`), loaded through `setSampleFile`
     (`src/core/SampleClip.cpp:1131-1137`).
   - AudioFileProcessor: `plugins/AudioFileProcessor/AudioFileProcessor.cpp:346` (save) and `:365-373`
     (load through `setAudioFile`, i.e. a `Sample`).
   - SlicerT: `plugins/SlicerT/SlicerT.cpp:691` (`m_originalSample.sampleFile()`).
   - Sf2Player: `plugins/Sf2Player/Sf2Player.cpp:591`. GigPlayer: `plugins/GigPlayer/GigPlayer.cpp:393`.
     Patman: `plugins/Patman/Patman.cpp:310`. SfzPlayer: `plugins/SfzPlayer/SfzPlayer.cpp:249`.
     Vestige: `plugins/Vestige/Vestige.cpp:352`.
   - Rack zones: `src/core/RackZones.cpp:87`. Clip import: `src/core/ControlCommandsClipImportFile.cpp:256`.
4. No caller passes `allowLocal = true`. An fff search for `toShortestRelative(` over `*.{cpp,h}` found
   only one-argument calls, plus the definition at `src/core/PathUtil.cpp:208`.
5. The only writer that emits `local:` into a document is the bundle writer
   (`src/core/DataFile.cpp:1187`, inside `copyResources`, `src/core/DataFile.cpp:1008`). It runs only
   when a save is made with resources. `render.stems` calls `saveProjectFile(tempProject)`, and the
   default is `withResources = false` (`include/Song.h`, `saveProjectFile(const QString & filename,
   bool withResources = false, ...)`).
6. A missing medium is not a difference between the parent and the child. A `src` whose file does not
   exist is reported ("Sample not found") and no sample is set (`src/core/SampleClip.cpp:1133-1137`,
   `plugins/AudioFileProcessor/AudioFileProcessor.cpp:369-373`). It is silent in the open session
   already, so the snapshot does not newly lose it.
7. Other path-bearing sections (`<subprojects>` path/audio, `src/core/ControlCommandsSubprojects.cpp:92-93`;
   video reference path, `src/core/VideoReference.cpp:165`; mastering sequence source,
   `src/core/MasteringSequence.cpp:118`) are link metadata. The audio a subproject contributes
   is placed as sample clips (point 3), and no renderer resolves these attributes.

The same design is already documented in the codebase. Collect-media reloads the collected document
from its real file, because `local:` resolves against the open project's directory at load
(`src/core/ControlCommandsCollectMedia.cpp:221-226`). After that load, the model holds the resolved paths.

No product or test file was changed, so there is no regression test and no fix patch (step 4/4b not applicable).

## Commands and exit codes

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-28 > .../logs/gates-1.log 2>&1; echo EXIT=$?` gave `EXIT=0`, `RESULT: PASS`
  (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
  doc-figures, complexity, file-length: all PASS).
- No build or ctest was run: nothing compiled changed.

## Self-check

- Verdict backed by evidence seen this session: yes, the file:line references above, each read with
  Read/sed or fff grep in this session.
- Regression test: none. This is a FALSE-POSITIVE and no product code changed. No test was added, so no
  skip (`QSKIP`/`QEXPECT_FAIL`) was introduced.
- Gates: feature_check exit 0, all PASS (logs/gates-1.log).
- Realtime/undo/control commands: untouched; no control command added.
- Registration: no new or modified product file, so no fork-sources/upstream-modifications entry is needed.
- ASK "regression test fails without the fix, passes with it": not applicable. There is no fix and no
  product change to revert, and submit_check reports "claim-only closure".
- ASK "test is deterministic": not applicable, because no test was added.
- ASK "fix at the cause and complete, every caller and sibling checked": no fix. For the verdict I
  checked the siblings that also serialise the session to the temporary directory (render.render
  `src/core/ControlCommandsProject.cpp:457-460`, render queue `src/core/ControlCommandsRenderQueue.cpp:100-103`,
  mastering run `src/core/ControlCommandsMasteringRun.cpp:215`, bounce-in-place
  `src/core/BounceInPlace.cpp:202`). They all use the same `saveProjectFile` path, and evidence points 3-5
  cover them the same way.
- ASK "no collateral damage": nothing changed, so old projects load exactly as before.
- ASK "FALSE-POSITIVE: the code (file:line)": evidence points 1-7 above, mainly
  `src/core/PathUtil.cpp:222`, `src/core/SampleBuffer.cpp:116`, `src/core/Song.cpp:2096` and
  `src/core/ControlCommandsRenderStems.cpp:395` with `include/Song.h` default `withResources = false`.
- submit_check: `python3 .../submit_check.py <worktree> new-p17-28 > .../logs/submit-1.log 2>&1; echo EXIT=$?`
  gave `EXIT=0`, `RESULT: PASS - submit`.
- Unverified: I did not run an empirical end-to-end check (a project with a `local:` sample, rendered
  through `render.stems`). The verdict rests on the code path above.

Delegation: Sonnet was asked to inventory every path-storing save/load site. It returned no findings
because its toolset had no code search, so I did that inventory myself with the fff tools. Haiku ran the
feature_check gate and reported the table, which I checked against logs/gates-1.log.

## Other findings

- None.
