FALSE-POSITIVE

# gui-1129: "Revision restore changes the project file, not the open session"

The finding bundles three observations. Each is the documented, deliberate contract of the
revision timeline, so there is no defect to fix and no product change in this commit.

## Evidence (read this session)

1. **"The list initially contained one backup after two saves."**
   `include/ProjectRevisions.h:63-68`: `rotateProjectRevision` rotates the file that is already on disk
   into `.rev0`; "when the file does not exist nothing is rotated (a first save has no previous revision)".
   Save 1 creates the file with nothing to retain; save 2 retains save 1's bytes. One retained
   entry after two saves is therefore the specified count (n saves keep n-1 prior revisions, up to
   `Keep = 3`, `ProjectRevisions.h:56`). The list never reports the working file as a revision
   (`src/core/ControlCommandsRevisions.cpp:311-312`).

2. **"Compare displayed counts such as 'Comparison: 10 value(s)'."**
   `src/core/ControlCommandsRevisions.cpp:310-317`: the command description says the comparison is a
   STRUCTURAL summary of per-tag element counts and "not a semantic diff"; the musical diff is
   `tools/mmpz-git`'s. `docs/KNOWN-LIMITATIONS.md:2244-2247` and `:2268-2269` state the same for
   **Compare With Now**. `docs/050-features/Q050-438.md:73` repeats it.

3. **"Restore reported success, but the mute state remained visible."**
   `src/core/ControlCommandsRevisions.cpp:385-386`: "The session in memory is NOT reloaded: call
   project.open afterwards to work on the restored bytes." Also documented in
   `docs/KNOWN-LIMITATIONS.md:2252-2254` and `:2269-2270` (corrected 2026-11-05 for exactly this GUI
   route), `docs/A16-REVERSIBILITY.md:416-417`, `docs/050-features/Q050-438.md:74`, and
   `data/manual/index.html:926`. The manual and KNOWN-LIMITATIONS wording is pinned by
   `tests/src/gui/RevisionsDocsTest.cpp:246-248`, which fails if "does not reload" disappears.

The owner's expectation in the finding ("Restore brings the project back to that revision's state
(visible change)") contradicts this contract. It is not a code defect: reversing it is a product
decision, not a bug fix (see below).

## Why I did not change the contract

Making the GUI Restore reload the session would touch more than one line:
- It would reverse the contract named above and require rewriting the docs that
  `RevisionsDocsTest.cpp:246-248` pins. Changing those assertions is not something this job allows
  without a decision.
- `revisions.restore` is `true_inverse` with a recorded one-step undo that puts the file back
  (`ControlCommandsRevisions.cpp:381-384`, `recordRestoreUndoStep` at `:452`). A reload through
  `project.open` pushes its own session snapshot (`ControlCommandsProjectFiles.cpp:520-535`), so one
  GUI click would become two undo steps and the file-undo would no longer match the session.
- A reload discards the open session's unsaved edits, which the Restore confirmation does not
  currently warn about.
- No new control command may be added for a bug fix.

I ran no build or test: there is no product change, so there is no red/green pair to prove.

## Commands run

None that build or test. Evidence was gathered by reading the files cited above.

## Other findings

- UX gap (not fixed, needs an owner decision): the GUI Restore confirmation and success message do
  not say that the open session was not reloaded. A follow-up could either add that sentence to the
  confirmation or offer "Restore and Reopen" as a single checkpointed step.
- None else.

## Self-check

- Regression test fails without the fix / passes with it: not applicable, no product change (FALSE-POSITIVE); no exit codes to report.
- Determinism: no test added, so no timing or races.
- Fix at the cause, callers and siblings: nothing changed. I read the `revisions.restore` handler (`ControlCommandsRevisions.cpp:402-470`), the Restore/Compare row actions (`src/gui/CommandLists.cpp:32-44`) and `project.open` (`ControlCommandsProjectFiles.cpp:520-624`) to confirm the contract holds on each path.
- Collateral damage: none; no file under `src/`, `include/` or `tests/` changed.
- Contract that shows the verdict: `ControlCommandsRevisions.cpp:385-386`, `:310-317`, `include/ProjectRevisions.h:63-68`, `docs/KNOWN-LIMITATIONS.md:2252-2254`, `:2269-2270`, pinned by `tests/src/gui/RevisionsDocsTest.cpp:246-248`.
- Verdict is FALSE-POSITIVE with file:line evidence for each of the three observations (above).
- No test was added: no product change, so nothing to fail without a fix. No skip, `QSKIP` or
  `QEXPECT_FAIL` was added.
- No file under `src/` or `include/` changed, so there is no GUI, Song*, Record*, Undo*, Transport*
  or AudioEngine* change and no screenshot or state-sequence is required.
- No new function, so no CCN or file-length change; no control command added.

Delegation: none. The job was a read-only verdict on a documented contract, smaller than writing a
request; no build or test run was needed, so no Haiku start was used.
