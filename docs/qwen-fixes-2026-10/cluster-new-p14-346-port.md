ALREADY-FIXED

# cluster new-p14-346-port - an invalid `folder` attribute can attach a track to folder ID 0

new-p14-346-port: ALREADY-FIXED

## What the finding said

> An invalid folder attribute can attach a track to folder ID 0. The folder attribute is
> converted with unchecked `toInt()`. Invalid text becomes 0, which is a valid track ID.

This unit is a port of cluster new-p14-346 onto this branch (train 050/m0-train-67). The
original fix exists as commit `fc2e0a2c99` ("fix(track): cluster new-p14-346 - an unparseable
folder/mixlink id names no folder, not id 0"), but neither it nor its report commit
`346c75abca` is an ancestor of this branch (verified this session:
`git merge-base --is-ancestor fc2e0a2c99 HEAD` -> no; same for `346c75abca`).

## Decision: ALREADY-FIXED on this branch, by cluster new-p14-347

The defect is already fixed here, by the sibling cluster new-p14-347 (commit
`d31ad301df`, an ancestor of HEAD), which generalised the checked read to all four
`TRACK_RESTORE_SCHEMA` attributes. Evidence read this session:

- `src/core/Track.cpp:95-100` - `TRACK_RESTORE_SCHEMA` declares `{ "folder", "-1" }`:
  absent/unparseable folder means "in no folder".
- `src/core/Track.cpp:137-143` - `trackRestoreInt()` reads with `toInt(&parsed)` and
  returns the schema default when the text does not convert. Its comment at
  `:125-136` names this exact case: "`folder=\"0\"` [is] a real folder id".
- `src/core/Track.cpp:1081` - `m_pendingFolderId = trackRestoreInt( element, "folder" );`
  (the only read site; `pendingFolderId` has exactly three readers: this write,
  `loadableParentFolder` at `src/core/Track.cpp:1100`, and
  `TrackContainer::resolveTrackFolders()` at `src/core/TrackContainerFolders.cpp:81`,
  which skips `folderId < 0` at `:82`).
- `src/core/Track.cpp:859-864` - `loadableParentFolder()` returns `nullptr` for
  `folderId < 0`, so a failed conversion (-1) links nothing.
- `src/core/ProjectIds.cpp:220` (`s_next = 0` in `reset()`) and `:206-209`
  (`allocate()` returns `s_next` first) - id 0 is live, which is why the defect
  mattered and why only UNPARSEABLE text may be rejected, never the number 0.
- `src/core/Track.cpp:740` - the writer emits `folder` only when the track has a
  parent, as a number, so every file this build writes still loads identically.
- The mixlink sibling is covered by the same helper (`src/core/Track.cpp:1096-1097`)
  and already pinned by `unreadableAttributeTextTakesTheDeclaredDefault`
  (`tests/src/core/TrackFolderTest.cpp:1668`).

The original 346 fix used a helper named `trackRestoreId()` for the two id attributes;
347's `trackRestoreInt()` subsumes it (identical `ok`-checked-to-default logic). Porting
`fc2e0a2c99` verbatim would conflict with 347's already-merged generalisation and change
nothing, so no product code was changed in this job. The one piece of 346 that was NOT on
this branch is its folder regression test - 347's slot pins `visible`/`mixlink`/
`autolanes` but never puts a folder at id 0 behind a `folder="bad"` child - so that test
is ported here as the branch-local guard (see below).

## Sibling paths checked (the title's "invalid folder attribute", every meaning of it)

- **Project-file attribute `<track folder="...">`** - the finding. Checked read above;
  pinned by the new slot.
- **Control command `track.set_folder` with `folder` = a malformed string** - the
  folder argument goes through `control::resolveTrack`
  (`src/core/ControlCommandsTrackFolder.cpp:69`, `destinationFolder`), which calls
  `idToIndex(id, "trk-")` (`src/core/ControlEditSupport.cpp:135`). `idToIndex`
  (`src/core/ControlVocabulary.cpp:193-211`) requires a `trk-` prefix and ASCII-digit
  suffix and returns -1 otherwise, so `"bad"`, `""`-as-id and `"trk--0"` are refused
  typed (`InvalidArgs`/`NotFound`) and can never resolve to folder 0. An empty `folder`
  string is the documented "container root" (`ControlCommandsTrackFolder.cpp:67`), not
  an id. `"trk-0"` legitimately names the folder at id 0, as it should.
- **Import/paste `settleFolder()`** (`src/core/ControlCommandsImportTracks.cpp:128-136`)
  reads the attribute with `toInt(&ok)` and removes it when unparseable or when the
  named folder is absent from this project. Already checked; unchanged.
- **Visibility-set ids** (`src/core/TrackContainerFolders.cpp:163-173`) drop unparseable
  tokens with the same "must NOT join the set as 0" rule. Unchanged.

## Regression test (ported from fc2e0a2c99, adapted to trackRestoreInt)

`tests/src/core/TrackFolderTest.cpp` (existing suite, already registered):

- Fixtures `projectWithFolderZero()` / `folderZeroChildElement()` (lines ~160-190): a
  folder carrying `id="0"` and a child naming it with a supplied text value.
- Slot `anUnparseableFolderAttributeNamesNoFolder()` (`:1707`): loads
  `folder="bad"` through the real `Song::loadProject` and asserts the child has no
  parent and the folder has no children; then the positive control
  (`folder="0"` still attaches, via the single-element `loadSettings` path)
  and the checkpoint-restore half (`folder="bad"` on reload takes the child back out).

Deterministic: hand-written project file with explicit ids, loaded synchronously; no
timers, sleeps, threads or wall clock.

## Commands and EXIT codes (this session)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-346-port.r2/logs`
(`LOGS` below). Build/test commands were never piped; exit codes are the unpiped `$?`.

| # | Command | EXIT | Log / result |
|---|---|---:|---|
| 0 | `cmake --build build --target TrackFolderTest -j4` (baseline, before the test) | 0 | `build-1-baseline.log` |
| 0b | `cd build/tests && ctest -R TrackFolderTest --output-on-failure` (baseline) | 0 | `test-1-baseline.log` - TrackFolderTest Passed |
| 1 | `cmake --build build --target TrackFolderTest -j4` (new slot, product untouched) | 0 | `build-2-test.log` |
| 2 | `cd build/tests && ctest -R TrackFolderTest --output-on-failure` | 0 | `test-2-new.log` - Passed; `./TrackFolderTest anUnparseableFolderAttributeNamesNoFolder unreadableAttributeTextTakesTheDeclaredDefault` (`test-3-slots.log`): both slots PASS, `Totals: 4 passed` |
| 3 | revert-check save: `git diff -- src/core/Track.cpp > LOGS/fix-revert.patch` (one-line unchecked read restored, see below) | 0 (DIFF_EXIT) | `fix-revert.patch` |
| 4 | `cmake --build build --target TrackFolderTest -j4` (with the unchecked read) | 0 | `build-3-reverted.log` |
| 5 | **RED** `cd build/tests && ctest -R TrackFolderTest --output-on-failure` | **8** | `test-4-reverted.log` - `FAIL! : TrackFolderTest::anUnparseableFolderAttributeNamesNoFolder() 'typo->parentFolder() == nullptr' returned FALSE. (folder="bad" attached the track to the folder that happens to carry id 0)`; `Totals: 45 passed, 1 failed` |
| 6 | restore: `cp LOGS/Track.cpp.good src/core/Track.cpp` + `cmp` against the backup | 0 (RESTORE_EXIT, CMP_EXIT) | byte-identical |
| 7 | `cmake --build build --target TrackFolderTest zene -j4` | 0 | `build-4-restored.log` |
| 8 | **GREEN** `cd build/tests && ctest -R TrackFolderTest --output-on-failure` | 0 | `test-5-restored.log` - Passed |
| 9 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` - all 8 gates PASS, `RESULT: PASS` |

Step 3-8 detail (the "fails without the fix" proof for an ALREADY-FIXED verdict): there
is no product diff of mine to revert, so the revert is the pre-347 line itself -
`src/core/Track.cpp:1081` temporarily replaced with the original unchecked form
`element.attribute( "folder", trackRestoreDefault( "folder" ) ).toInt()`
(the exact statement `fc2e0a2c99` replaced). With it, only the new slot fails (step 5,
EXIT 8); with the branch's checked read restored byte-for-byte, the whole suite passes
(step 8, EXIT 0). The backup/restore is recorded in `fix-revert.patch` and the `.good`
copy in the log folder; `git diff` after restore shows product files untouched.

Gate table (`gates-1.log`):

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

Registration: `tests/src/core/TrackFolderTest.cpp` already existed and is listed in
`tests/CMakeLists.txt:1388` / `tests/all-sources.txt:3435`, so no new-file registration
was needed; the change is declared in `tests/upstream-modifications.txt` (appended last
line, file ends with a newline - verified with `od`). No product file changed, so
`tests/fork-sources.txt` is untouched. No control command was added, so the
snapshot canary is untouched.

## Files committed

- `tests/src/core/TrackFolderTest.cpp` (fixtures + `anUnparseableFolderAttributeNamesNoFolder`)
- `tests/upstream-modifications.txt` (ledger line for the test change)
- `docs/qwen-fixes-2026-10/cluster-new-p14-346-port.md` (this report)

No product code changed: `src/core/Track.cpp` is byte-identical to HEAD (step 6 `cmp`).

## Self-check

`submit_check.py` asks (bug-fix form), each answered with this session's evidence:

- **The regression test FAILS with the product change reverted and PASSES with it.**
  There is no product change of mine; the revert stands in for the original defect:
  steps 3-5 above - unchecked read restored, rebuild EXIT 0 (`build-3-reverted.log`),
  ctest EXIT **8** (`test-4-reverted.log`), the new slot failing on
  `typo->parentFolder() == nullptr` with the finding's exact symptom. Restored
  byte-for-byte (`cmp` EXIT 0), rebuild EXIT 0 (`build-4-restored.log`), ctest EXIT
  **0** (`test-5-restored.log`). Before the revert experiment the same slot also passed
  on the untouched branch (step 2, EXIT 0, `test-3-slots.log`), which is the
  ALREADY-FIXED claim's positive side.
- **The test is deterministic.** A literal project file with explicit ids (`id="0"`
  folder, `id="1"` child) is written to a `QTemporaryDir` and loaded through
  `Song::loadProject`; the single-element half re-loads a hand-built `<track>` element
  through `Track::loadSettings`. No wall clock, sleep, timer, thread or race; nothing
  is timing-dependent, so no seam was needed.
- **The fix is at the cause and complete: every caller and sibling checked.**
  The cause (unchecked `toInt()` on the `folder` attribute) is already fixed at the
  single read site `src/core/Track.cpp:1081` by 347's `trackRestoreInt`
  (`:137-143`), whose three consumers of `m_pendingFolderId` were all read this
  session (`loadableParentFolder` `:859-864`, `resolveTrackFolders`
  `TrackContainerFolders.cpp:81-82`, and the write at `:1081` itself).
  Siblings checked and left consistent, each already checked: control-command folder
  ids (`idToIndex`, `ControlVocabulary.cpp:193-211` - digit-only, so `"bad"`/`"trk--0"`
  can never become 0), import/paste `settleFolder` (`ControlCommandsImportTracks.cpp:128-136`,
  `toInt(&ok)`), and visibility-set tokens (`TrackContainerFolders.cpp:163-173`).
  No sibling was changed because none shares the defect.
- **No collateral damage: old projects and saved data still load as before.**
  No product code changed at all in this job. The checked read itself (347's, already
  on the branch) accepts every numeric id including `"0"` - asserted by the new slot's
  positive control and by `unreadableAttributeTextTakesTheDeclaredDefault` - and the
  writer (`src/core/Track.cpp:740`) emits only numeric ids when a parent exists, so
  every file this build writes parses exactly as before. The full `TrackFolderTest`
  family passes (step 8). No limit or check was added by this job.
- **ALREADY-FIXED evidence:** `src/core/Track.cpp:137-143` (`trackRestoreInt`),
  `:1081` (the folder read), `:95-100` (schema default -1), and
  `src/core/TrackContainerFolders.cpp:82` (the `< 0` skip), from commit `d31ad301df`
  (cluster new-p14-347), an ancestor of HEAD verified in this session; the original
  346 commit `fc2e0a2c99` is NOT an ancestor, checked the same way. Realtime/undo:
  nothing was added anywhere - the only new code is a test slot and two fixture
  helpers in a test file; no audio-thread, undo or command surface exists in this diff.

## Other findings

- The sibling cluster new-p8-72-port (`track.set_folder` refusing a MISSING `folder`
  argument) is also not an ancestor of this branch: `src/core/ControlCommandsTrackFolder.cpp:309-312`
  still requires only `track`, so omitting `folder` still silently means the container
  root there. That is that cluster's finding, not this one's (here the attribute is
  present but unparseable, in a project file); reported, not fixed in this job.
- `src/core/Track.cpp:883` compares the persisted `type` attribute with an unchecked
  `toInt()`, but only to print a warning (documented in cluster-new-p12-287-port); not
  this defect and left alone.
