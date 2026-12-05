FALSE-POSITIVE

# cluster new-p12-72: "Partial section loading can discard the append-only provenance journal"

new-p12-72: FALSE-POSITIVE

## The finding

`documentIndex()` (`src/core/DocumentIndex.cpp:246`) indexes every `<song>` child except `z:index`,
`head` and `z:unclaimed` (`:256-258`), so `z:provenance` gets an index row. The finding says a partial
reader can pass `z:provenance` to `reduceDocumentSections()`, which removes the journal before
parsing, "and a later save may lose history".

## Verdict and evidence

Both halves of that sentence are correct. The conclusion does not follow from them, because the
session is read-only and the file is never touched:

1. **Indexing the journal is intended.** `docs/SAVE-CANONICAL-STABILITY.md:100-112` ("The declared
   exception: the journal's own index row") says `documentIndex()` writes a row for the journal on
   purpose. The v2 container derives its entry set from the index rows, and
   `tests/src/core/ProjectContainerTest.cpp` pins `z:provenance` as one of the tree's sections.
   "Dropping the row would drop the journal from a v2 container, which is data loss rather than a
   stability fix." The finding's first suggested fix ("keep provenance out of the skippable index")
   would therefore *cause* the loss it is trying to prevent. Skipping `z:provenance` is also pinned
   as supported behaviour by `tests/src/core/DocumentSectionsTest.cpp:203-214, 238-240, 294-295`.
2. **A skip is only ever requested by the caller.** `project.open`'s `sections` argument becomes
   `skipSections` unchanged (`src/core/ControlCommandsProjectFiles.cpp:640-647`), and then goes to
   `Song::loadProject` → `DataFile` → `DataFile::reduceAndParse` (`src/core/Song.cpp:2048`,
   `src/core/DataFile.cpp:2860-2886`). No product code chooses to skip the journal on its own.
3. **A partial session cannot write a save.** What was actually removed becomes
   `m_notLoadedSections` (`src/core/Song.cpp:2116`), and `isPartialLoad()` is
   `!m_notLoadedSections.isEmpty()` (`include/Song.h:197-200`). `Song::saveProjectFile` refuses
   every write from such a session before it builds a document (`src/core/Song.cpp:2498-2506`:
   "Every writer therefore refuses, including the temporary project files render.stems and the
   mastering run take"). The control `project.save` refuses before rotating revisions
   (`src/core/ControlCommandsProjectFiles.cpp:256-265`). The skipped journal stays byte-for-byte in
   the file on disk, so no history is lost.
4. **Undo and checkpoint restores keep the session read-only.** `captureUndoSnapshot` refuses a
   partial session unless the caller collects its skip list (`src/core/SongUndoSnapshot.cpp:68-69`).
   `restoreUndoSnapshot` puts that list back (`:132`), so a restored session is still partial and
   still refuses to save.
5. **An existing test covers the contract.**
   `PartialLoadTest::aPartialLoadRefusesToSave` (`tests/src/core/PartialLoadTest.cpp:325-348`)
   asserts that `saveProjectFile` returns false, writes no file, and names the skipped sections.

The append-only `<z:provenance>` journal is listed as by-design in the job's "Verified facts"
list. (`AGENTS.md` is not in this worktree, so its line could not be cited; the design statement
cited above is `docs/SAVE-CANONICAL-STABILITY.md:100-112`.)

Because no defect was found, there is no product change and no regression test.

6. **No other writer saves a partial session.** Every product `saveProjectFile` caller goes through
   the guard at `src/core/Song.cpp:2498`. That includes autosave (`src/gui/MainWindow.cpp:1891`), the
   collab snapshot (`src/core/CollabSessionSync.cpp:174`), render.stems, the mastering run, bounce,
   freeze and scripts. The only other `buildProjectDocument` caller is the in-memory undo snapshot
   (`src/core/SongUndoSnapshot.cpp:76`), which removes `<z:provenance>` by design and never writes
   the project file. The CLI dump (`src/core/main.cpp:766-770`) builds `DataFile(path)` with no skip
   list, so it always loads the whole file.

## Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-72.r1/logs/`.

| # | command | EXIT |
|---|---|---|
| 01 | `cmake --build build --target zene PartialLoadTest DocumentSectionsTest DocumentIndexTest -j4 > logs/01-build.log 2>&1` | 0 |
| 02 | `cd build/tests && ctest -R 'PartialLoadTest\|DocumentSectionsTest\|DocumentIndexTest' --output-on-failure > logs/02-ctest.log 2>&1` | 0 ("100% tests passed out of 3": DocumentIndexTest, DocumentSectionsTest, PartialLoadTest) |
| 03 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/03-feature-check.log 2>&1` | 1. See below: the environment blocked it |
| 04 | each gate `feature_check.py` defines, run from the worktree (`logs/04-gates-individual.log`, per-gate `logs/04-gate-<name>.log`) | fork-sources 0, all-sources-reproduce 0, no-upstream-regression 0, check-namespace 0, no-tautology 0, doc-figures 0, file-length 0, complexity 2 |

**Gate step: partly BLOCKED by the environment.** `feature_check.py` crashed before printing its
table. Its `base_listings()` (line 60) runs
`git -C ~/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9…`,
and the lane guard refused it ("bunny-guard: ... is not allowed in a Bunny lane", exit 97, log 03).
No cached baseline exists for this base. I did not work around the guard. Instead I ran the eight
gate commands the script defines (its `SIMPLE` and `RATCHET` lists) directly (log 04). The six
exit-0 gates and file-length pass. The complexity gate exits 2 with
"complexity-gate: lizard is not installed" (`logs/04-gate-complexity.log`), which is an environment
gap. This branch changes no source file, only this report, so neither ratchet gate can have a new
item in a changed file.

## Self-check

`submit_check.py <worktree> new-p12-72` (log `05-submit-check.log`, before this commit: EXIT=1,
with FAILs for "nothing committed" and "working tree clean", both fixed by this commit, plus the
gates row).

- **Commits / clean tree:** this report is the only change and is committed. `git status` is clean
  afterwards.
- **gates (feature_check.py): FAIL, BLOCKED by the environment and not by this change.** The script
  stops at `base_listings()` because the lane guard refuses its `git checkout` in the shared
  `gate-baselines/tree` (exit 97, log 03). Each gate command the script defines was run directly:
  six passed with exit 0, file-length passed with exit 0, and complexity exited 2 because `lizard`
  is not installed (log 04). The diff is a single Markdown file, so neither ratchet gate can report
  a new item in a changed file.
- **Regression test fails without the fix and passes with it:** not applicable. The verdict is
  FALSE-POSITIVE with no product change, so there is nothing to revert. The behaviour that answers
  the finding is already pinned by `PartialLoadTest::aPartialLoadRefusesToSave`
  (`tests/src/core/PartialLoadTest.cpp:325`), which passed this session (log 02, EXIT=0).
- **Deterministic:** no new test. The cited existing test uses a `QTemporaryDir` fixture and a
  synchronous `saveProjectFile` call, with no timing, sleeps or threads.
- **Fix at the cause and complete / callers and siblings:** there is no fix. All writer paths were
  checked (point 6 above): every product `saveProjectFile` caller is behind the
  `isPartialLoad()` guard (`src/core/Song.cpp:2498`), and the control `project.save` has its own
  guard (`src/core/ControlCommandsProjectFiles.cpp:256`).
- **No collateral damage:** no product file changed, so loading and saving behave exactly as
  before.
- **FALSE-POSITIVE evidence:** `src/core/Song.cpp:2498-2506` (a partial session refuses every save),
  `src/core/SongUndoSnapshot.cpp:68-69,132` (undo and checkpoint restores keep it partial), and
  `docs/SAVE-CANONICAL-STABILITY.md:100-112` (the journal's index row is intended, and removing it
  would drop the journal from v2 containers).

Delegation: Haiku (1) listed every project-writer path and whether it is behind the partial-load
guard; I spot-checked the key lines myself. Note that it reported walking the tree with a Python
script, which this session's search rules forbid, so its list is treated as a lead and only the
lines re-read here are cited. Haiku (2) built `zene` plus the three test targets and ran ctest
(logs 01/02, which I re-read). Haiku (3) was a wasted no-op start of mine. DeepSeek (1) tried
`feature_check.py`, but its sandbox cannot write the log folder; I re-ran the gates myself (logs
03/04). There was no Sonnet task, because no test or fix had to be written. The DeepSeek attempt
may have left `/tmp/fc-logs-new-p12-72` outside the worktree.

## Other findings

- `feature_check.py` cannot run in a guarded lane when the base has no cached baseline: its
  `git checkout` in `gate-baselines/tree` is refused (exit 97).
- `tests/complexity-gate.sh --check` exits 2 on this machine because `lizard` is not installed.
