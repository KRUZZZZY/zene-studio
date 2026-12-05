FALSE-POSITIVE

new-p21-8: FALSE-POSITIVE

The finding says the `track.add` redo lambda keeps a raw `Song*`
(`src/core/ControlCommandsArrangement.cpp:239`) and that this pointer dangles if the
Song is replaced or destroyed before the redo runs. On this branch the Song instance
is never replaced, and it cannot be destroyed while the recorded redo exists: it is
allocated once in `Engine::init`, deleted once in `Engine::destroy`, and the
`ProjectJournal` that owns the redo closure is deleted immediately before it
(`Engine.cpp:129` versus `:131`). Every
project replacement resets the same object in place and clears the journal, so a
`track.add` step recorded in one document cannot be redone in the next. No product
file was changed.

## Evidence (file:line, this worktree)

- `include/Engine.h:71-73` — `static Song * getSong() { return s_song; }`. The accessor
  only reads the singleton; there is no `setSong`/`replaceSong` anywhere in `src/` or
  `include/` (searched; the only hits are unrelated local helpers
  `ControlCommandsMasteringSequence.cpp:245` and `NotePlayHandle::setSongGlobalParentOffset`).
- `src/core/Engine.cpp:49` `Song * Engine::s_song = nullptr;` and `:73`
  `s_song = new Song;` inside `Engine::init` — the only assignment to the pointer in
  product code (a search for `s_song =` and `new Song` finds no other).
- `src/core/Engine.cpp:131` `deleteHelper( &s_song );` — the only deletion.
  `deleteHelper` (`include/Engine.h:134-136`) sets the pointer to null before deleting.
- `src/core/Engine.cpp:129` `deleteHelper( &s_projectJournal );` runs before `:131`.
  The redo closure is owned by the journal: `control::addUndoStep`
  (`src/core/ControlReversibility.cpp:147-152`) forwards to
  `ProjectJournal::addJournalAction` (`src/core/ProjectJournal.cpp:314-327`), which
  stores the undo/redo `std::function` pair in a CheckPoint on `m_undoCheckPoints`.
  Teardown also stops journalling at `:99` and calls `s_song->clearProject()` at
  `:114`, whose last act is `clearJournal()` (`src/core/Song.cpp:1934`,
  `m_undoCheckPoints.clear()` at `src/core/ProjectJournal.cpp:442`). So even at
  shutdown the recorded step is gone before the Song is freed.
- `src/core/Song.cpp:1777` — the documented contract: "The Song object survives
  project replacement, so issue a fresh path identity here." `Song::clearProject`
  (defined `:1762`) ends with `Engine::projectJournal()->clearJournal();` at `:1934`.
  Both replacement paths go through it: `Song::createNewProject` (`:1944`, clears at
  `:1967`) and `Song::loadProject` (`:2080`, clears at `:2167`). A redo therefore
  cannot run against a document the step was not recorded in.
- `src/core/ControlCommandsProjectLifecycle.cpp:247` `registerProjectNew` takes
  `Song* song = Engine::getSong();` (`:266`) and calls `song->createNewProject()` at
  `:282` / `song->createNewProjectFromTemplate()` at `:278`. `project.new` never
  allocates, replaces or deletes a Song.
- The captured pointer is the singleton: the handler reads it at
  `src/core/ControlCommandsArrangement.cpp:214` (`Song* song = Engine::getSong();`),
  one line from the same accessor the proposed "fix" would call inside the lambda.
  Replacing the capture with `Engine::getSong()` in the redo half would return the
  identical pointer today, so it changes no behaviour.
- The proposed fix is not even strictly safer: the one place where `Engine::s_song` is
  nulled while the Song object is alive is the test seam
  `tests/src/core/DeviceDspTestParts2.h:186-196`. Resolving `Engine::getSong()` inside
  the lambda would hand `nullptr` to `createTrackOfType`, which dereferences it
  immediately (`src/core/ControlCommandsArrangement.cpp:81`
  `song->addPatternTrack()`). The capture cannot observe that null.

## Why there is no regression test (and none could exist)

A test that fails without the "fix" needs the Song pointer to change identity or be
freed while a `track.add` redo step is live. Neither is reachable from product code:
the only allocation is `Engine.cpp:73`, the only deletion `Engine.cpp:131` (with the
journal freed first at `:129`), and every replacement path clears the journal
(`Song.cpp:1934`). A test that forced the scenario would have to null or swap
`Engine::s_song` by hand, i.e. test a state the product never enters; with the
proposed change such a test would in fact make the redo lambda dereference null. The
existing suites that drive the exact lambda are run below instead.

## Test matrix

| Path | What the code does | Evidence |
| --- | --- | --- |
| Normal: `track.add`, `control.undo`, `control.redo` | the redo half runs `createTrackOfType(type, song)` with the captured pointer and re-creates the track | `ControlSuccessPathsTest::failedBuiltInDocumentSaveKeepsCurrentSession` (`tests/src/core/ControlSuccessPathsTest.cpp:651-655`) seeds `track.add`, undoes it and redoes it, asserting the track is back: PASS with EXIT=0 (`test-4.log`, HOME pointed at a writable scratch dir). `ReversibilityUndoTest::trackAddIsOneUndoableStep` (`tests/src/core/ReversibilityUndoTest.cpp:95`) covers the undo half. |
| Failure: refused add | `control::readNewTrackSpec` returns before any step is recorded (`src/core/ControlCommandsArrangement.cpp:230`), so no closure exists to dangle | code read; no new test (nothing to prove about the capture) |
| Exhaustion: the undo budget drops the step | the closure lives in the journal CheckPoint (`ProjectJournal.cpp:314-327`); dropping the step drops the closure with it | code read; no pointer is kept outside the journal |
| Reconfiguration: `project.new` / `project.open` between undo and redo | `Song::clearProject` clears the journal (`Song.cpp:1934`) while the load resets the document (`loadProject` calls it at `:2167`), so the step is gone | code read |
| Audio thread | the redo closure runs from `ProjectJournal` on the control thread; no product change, nothing new allocates or locks on the audio path | no diff to `src/` |
| Supported platforms | no code changed; the tree's gates pass | `gates-1.log`, EXIT=0 |

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-8.r1/logs`

| Evidence | Command | Result |
| --- | --- | --- |
| Feature gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-8 > .../gates-1.log 2>&1; echo EXIT=$?` | EXIT=0, `RESULT: PASS` (8 rows) |
| Build the two undo families | `cmake --build build --target ControlEditCommandsTest ReversibilityUndoTest -j4 > .../build-1.log 2>&1; echo EXIT=$?` | EXIT=0 |
| Run them | `cd build/tests && ctest -R '^(ControlEditCommandsTest|ReversibilityUndoTest)$' --output-on-failure > .../test-1.log 2>&1; echo EXIT=$?` | EXIT=0, 2/2 passed |
| Build the redo-driving case | `cmake --build build --target ControlSuccessPathsTest -j4 > .../build-2.log 2>&1; echo EXIT=$?` | EXIT=0 (queued ~35 min behind the shared build guard) |
| Whole family, plain environment | `cd build/tests && ctest -R '^ControlSuccessPathsTest$' --output-on-failure > .../test-2.log 2>&1; echo EXIT=$?` | EXIT=8: 15 passed, 3 failed. All three fail in SETUP, before touching the code under test: `controllerFeedbackTakeoverAndTemplates` cannot write `/home/kruzzzzy/Documents/Zene Studio/...`, and both `failedBuiltInDocument*` cases fail at `QDir().mkpath(cacheLocation)` / `mkpath(templateDir)`. `mkdir -p /home/kruzzzzy/.cache/zene-test-dir` and `mkdir -p "/home/kruzzzzy/Documents/Zene Studio"` both answer `Read-only file system` in this sandbox. |
| The redo case, cache pointed at a writable HOME | `cd build/tests && mkdir -p <run>/tmp/home && HOME=<run>/tmp/home QT_QPA_PLATFORM=offscreen ./ControlSuccessPathsTest failedBuiltInDocumentSaveKeepsCurrentSession > .../test-4.log 2>&1; echo EXIT=$?` | EXIT=0, `PASS : ControlSuccessPathsTest::failedBuiltInDocumentSaveKeepsCurrentSession()` (3 passed, 0 failed). An earlier attempt with only `XDG_CACHE_HOME` set still hit the read-only `~/.cache` (`test-3.log`, EXIT=1). |
| Pre-submit check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-8 > .../submit-check-2.log 2>&1; echo EXIT=$?` | EXIT=0, `RESULT: PASS - submit`. The first run (`submit-check-1.log`) was also EXIT=0 and PASS; the second followed the report update and the clean tree. |

## Files committed

- `docs/qwen-fixes-2026-10/cluster-new-p21-8.md` (this report). No product file, no
  test file was changed.

## Self-check

- **Regression test fails without the change, passes with it.** Not applicable: the
  verdict is not-real, there is no product change to reverse and no new test. The
  scenario the finding names is unreachable (`src/core/Engine.cpp:73`, `:129`, `:131`;
  `src/core/Song.cpp:1934`); a test could only be written by nulling or swapping
  `Engine::s_song` by hand, which is not product behaviour.
- **Deterministic, no timing.** No new test. The suites run above drive the registry
  synchronously and use no sleeps or wall-clock reads. The single redone case was run
  with `HOME` pointed at a scratch directory (`test-4.log`) because this sandbox
  mounts `~/.cache` and `~/Documents` read-only; that is an environment override, not
  a timing seam, and the case still runs one synchronous `invoke` chain.
- **Fix at the cause and complete; callers and siblings checked.** No fix. The
  sibling that could disagree is the undo half of the same step
  (`src/core/ControlCommandsArrangement.cpp:234-238`), which captures no `Song*` at
  all and resolves the track by id (`control::trackWithId`); the redo half uses the
  same pointer the handler captured at `:214`, and other journal actions that carry a
  `Song*` (`ControlCommandsDawProject.cpp:547-548`,
  `ControlCommandsInterchange.cpp:429-430`) rely on the same documented singleton
  contract (`Song.cpp:1777`).
- **No collateral damage.** No product or data format change: nothing to load
  differently, no limit or check added. The 3 failures in the plain family run
  (`test-2.log`, EXIT=8) are setup failures from the read-only mounts, reproduced by
  `mkdir -p` answering `Read-only file system`; the same cases pass once the cache
  lives under a writable HOME (`test-4.log`, EXIT=0).
- **Verdict evidence.** `include/Engine.h:71-73`, `:134-136`; `src/core/Engine.cpp:49`,
  `:73`, `:99`, `:114`, `:129`, `:131`; `src/core/Song.cpp:1762`, `:1777`, `:1934`,
  `:1967`, `:2080`, `:2167`; `src/core/ProjectJournal.cpp:314-327`, `:439-442`;
  `src/core/ControlReversibility.cpp:147-152`;
  `src/core/ControlCommandsArrangement.cpp:81`, `:214`, `:233-247`;
  `src/core/ControlCommandsProjectLifecycle.cpp:247`, `:266`, `:278`, `:282`.

## Round 2: proof manifest correction

Round 1 was sent back with "proof fits the claim: no artifact shows
`code-reference-or-test`". The verdict and the evidence above are unchanged; the
manifest was rewritten in this run's folder as pure `code-reference` artifacts, each
carrying the repository `path` **and** `file`, the `line` and the file's `sha256`, so
the record names the exact code the claim rests on.

The same checks were re-run in this run's log folder
(`/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-8.r2/logs`), and the cited lines
were re-read this session:

| Evidence | Command | Result |
| --- | --- | --- |
| Both undo families | `cd build/tests && ctest -R '^(ControlEditCommandsTest|ReversibilityUndoTest)$' --output-on-failure > .../r2/logs/test-1.log 2>&1; echo EXIT=$?` | EXIT=0, `100% tests passed out of 2` |
| The redo-driving case | `cd build/tests && HOME=<run>/tmp/home QT_QPA_PLATFORM=offscreen ./ControlSuccessPathsTest failedBuiltInDocumentSaveKeepsCurrentSession > .../r2/logs/test-2.log 2>&1; echo EXIT=$?` | EXIT=0, `Totals: 3 passed, 0 failed` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../r2/logs/gates-1.log 2>&1; echo EXIT=$?` | EXIT=0, `RESULT: PASS` |
| Pre-submit check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-8 > .../r2/logs/submit-check-1.log 2>&1; echo EXIT=$?` | EXIT=0, `RESULT: PASS - submit` |

Line numbers re-confirmed this session: `include/Engine.h:71`, `:73`, `:134`;
`src/core/Engine.cpp:49`, `:73`, `:99`, `:114`, `:129`, `:131`;
`src/core/Song.cpp:1762`, `:1777`, `:1934`, `:1967`, `:2080`, `:2167`;
`src/core/ProjectJournal.cpp:314`, `:439`, `:442`;
`src/core/ControlCommandsArrangement.cpp:79`, `:214`, `:239`;
`src/core/ControlCommandsProjectLifecycle.cpp:247`, `:266`, `:282`.

## Other findings

- None reported here; the sibling `track.add` creation path at
  `src/core/ControlCommandsArrangement.cpp:249-250` dereferences the created track
  without a null check while the redo half does check (`:241`). That asymmetry is
  outside this finding's scope and is not changed here.
