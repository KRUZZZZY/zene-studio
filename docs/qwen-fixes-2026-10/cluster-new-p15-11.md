FALSE-POSITIVE

# cluster new-p15-11 — Feedback undo callbacks retain a raw mixer pointer

## The finding

`src/core/ControlCommandsFeedback.cpp` (historical `:213`; today `:221-223` in `handleEnable` and
`:252-254` in `handleDisable`) records undo/redo closures that capture `Mixer*`:

```
   221	control::addUndoStep(
   222		[mixer]() { mixer->setFeedbackMode(false); },
   223		[mixer]() { mixer->setFeedbackMode(true); });
   ...
   252	control::addUndoStep(
   253		[mixer, edges]() { restoreEdges(mixer, edges); },
   254		[mixer]() { mixer->setFeedbackMode(false); });
```

The capture is exactly as described. The **consequence** is not: the state the finding needs — a
recorded step that is still *invokable* after its mixer has been destroyed or replaced — cannot be
reached in this product, because the mixer and the journal that owns the closures are one
process-lifetime pair, and the journal's destructor destroys the closures instead of running them.

## Evidence (read this session; commands below)

### 1. The mixer is a process-lifetime engine singleton — never replaced, and destroyed once at exit

- `include/Engine.h:66-69` — `Engine::mixer()` returns the one static `s_mixer`.
- fff grep `src/core/Engine.cpp s_mixer` returns **exactly three lines**:
  `:47 Mixer * Engine::s_mixer = nullptr;`, `:74 s_mixer = new Mixer;` (the only construction),
  `:120 deleteHelper( &s_mixer );` (the only destruction). There is no "replace" path to leak a
  stale pointer into.
- fff grep `src/ deleteHelper( &s_mixer` returns a **single** match, `src/core/Engine.cpp:120`.
- fff grep `src/ Engine::s_mixer` returns only `src/core/Engine.cpp:47` (the definition), so no
  other translation unit writes the pointer.
- fff grep `src/core/main.cpp Engine::destroy` returns only `src/core/main.cpp:1976`: product code
  tears the engine down once, at process exit (`Engine::init` is likewise only called from
  `main.cpp:1501` and `:1650`).

### 2. The closures are owned by the project journal, created and destroyed with the mixer

- `src/core/ControlReversibility.cpp:147-152` — `addUndoStep()` forwards the two `std::function`s to
  `Engine::projectJournal()`; with no journal it records nothing.
- `src/core/Engine.cpp:71` creates the journal in the same `Engine::init()` that creates the mixer
  (`:74`); `src/core/Engine.cpp:129` deletes the journal in the same `Engine::destroy()` that
  deletes the mixer (`:120`).
- `include/ProjectJournal.h:116` — `virtual ~ProjectJournal() = default;`. Destroying the journal
  destroys the stored closures; it does **not** invoke them. The mixer is therefore never
  dereferenced by a callback after it is freed: the pointer outlives its object by nine lines of
  teardown and is then deleted, unused.

### 3. Nothing can invoke a recorded step while the mixer is gone

- `src/core/ControlCommandsUndo.cpp:51-54` states the one unwind implementation: `control.undo` and
  `Edit > Undo` both call `ProjectJournal::undo()` (defined `src/core/ProjectJournal.cpp:136`).
  There is no second path that could run a closure without the journal.
- `src/core/main.cpp` shutdown order: the event loop returns at `:1952`; the control socket is
  closed at `:1961-1964`; `QApplication` is deleted at `:1972`; only then does `Engine::destroy()`
  run at `:1976`. No control command, GUI action or queued event can execute in the teardown
  window.
- `Engine::destroy()` itself runs no undo: `:99 stopAllJournalling()`, `:114 clearProject()`,
  `:120` delete mixer, `:129` delete journal.
- After teardown `deleteHelper()` nulls each static before deleting (`include/Engine.h:133-139`),
  so `Engine::projectJournal()` is null and `addUndoStep()` (`ControlReversibility.cpp:150`)
  records nothing and nothing can be replayed.

### 4. The raw capture is the intended contract for recorded steps in this codebase

Recorded steps act on the objects of the engine that owns the journal, and say so by capturing
them:

- `src/core/ControlCommandsBus.cpp:112-119` — `mixer.add_channel` / `add_bus` capture
  `[mixer, before]` and `[mixer]` exactly as the feedback group does.
- `src/core/ControlCommandsArrangement.cpp:239` — a track-creating step captures `[song, ...]`.

A lifetime-safe handle in this one file would leave those siblings inconsistent (DoD #3) and would
close no reachable path. The part of this family that *was* a real defect — an undo resolving
channel endpoints by position — is already fixed by the persistent-id capture in
`restoreEdges()` (`src/core/ControlCommandsFeedback.cpp:185-201`;
`docs/qwen-fixes-2026-10/cluster-new-p21-93.md:15`).

## Why there is no regression test and no product change

Any test of this finding would have to invoke a recorded step after its mixer died. The journal
that holds the step is deleted by the same `Engine::destroy()` that deletes the mixer, and both
statics are null afterwards, so no public or test path can construct that state: a test would pass
with and without a change, which DoD #2 forbids ("A test that passes without the fix is a wrong
test"). This report therefore changes no product file; the diff is this document only.

## Commands run, with exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-11.r1/logs`.

| what | command | log | EXIT |
| --- | --- | --- | --- |
| tree state | `git rev-parse HEAD; git status --porcelain; git log --oneline -1` | `evidence-1.log` | 0 |
| mixer/journal lifetime | `cat -n src/core/Engine.cpp \| sed -n '46,50p;70,76p;97,133p'` and `cat -n include/Engine.h \| sed -n '60,70p;130,140p'` | `evidence-2.log` | 0 |
| invoke path, destructor, siblings | `cat -n src/core/main.cpp \| sed -n '1950,1978p'`; `cat -n include/ProjectJournal.h \| sed -n '114,120p'`; `cat -n src/core/ControlCommandsUndo.cpp \| sed -n '50,55p'`; `cat -n src/core/ControlReversibility.cpp \| sed -n '143,160p'`; `cat -n src/core/ControlCommandsBus.cpp \| sed -n '106,120p'`; `cat -n src/core/ProjectJournal.cpp \| sed -n '136,140p'` | `evidence-3.log` | 0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` (PASS on all eight rows, `RESULT: PASS`) | 0 |
| gates, final tree | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-2.log` | 0 |
| completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p15-11` | `submit-1.log` | 0 |

The fff searches quoted above were run through the session's code-search tool against the worktree
(`src/core/Engine.cpp s_mixer` → three lines; `src/ deleteHelper( &s_mixer` → one line;
`src/ Engine::s_mixer` → one line; `src/core/main.cpp Engine::destroy` → one line).

## Self-check

- **Steps skipped:** no build and no test target was run, because no product file changed; the checks executed are the gates (table above) and the completion check. The verdict rests on the code read in `evidence-2.log` / `evidence-3.log`, not on a binary.
- **Regression test fails reverted, passes restored:** not applicable to a FALSE-POSITIVE with no
  product change. As argued above, the state the finding needs cannot be constructed through the
  journal (`ControlReversibility.cpp:147-152`, `ProjectJournal.cpp:136`, `main.cpp:1952-1976`), so
  any test would pass without a change. The diff contains no `src/`, `include/` or `plugins/` file.
- **Determinism:** no test was added; nothing in the evidence depends on wall-clock time, sleeps or
  races. The argument is a static lifetime argument over `Engine.cpp:71-74,97-131`.
- **At the cause and complete:** there is no fix to be partial. Every sibling of the capture was
  checked and stays as it is: `ControlCommandsBus.cpp:112-119` (mixer-bound step, same capture),
  `ControlCommandsArrangement.cpp:239` (`song` capture), and the channel-endpoint handling of the
  same family in `ControlCommandsFeedback.cpp:185-201` (already persistent-id based).
- **No collateral damage:** no product file, project data or save path changed; gates report
  this report is the only changed file (`gates-2.log`: 1 changed file).
- **FALSE-POSITIVE evidence:** `include/Engine.h:66-69`, `src/core/Engine.cpp:47,71,74,99,120,129`,
  `include/ProjectJournal.h:116`, `include/Engine.h:133-139`, `src/core/main.cpp:1952,1961-1964,1972,1976`,
  `src/core/ControlCommandsUndo.cpp:51-54`, `src/core/ProjectJournal.cpp:136`.

## Other findings

- **Teardown order (hardening, not changed).** `Engine::destroy()` deletes the mixer
  (`src/core/Engine.cpp:120`) nine lines before the journal that holds recorded steps (`:129`). It
  is unreachable today because the event loop, the control socket and the application object are
  gone first (`main.cpp:1952-1976`) and the journal's destructor never runs the closures
  (`include/ProjectJournal.h:116`). If the mixer ever becomes replaceable — an audio-device switch
  that recreates it, for example — every recorded step in the codebase would dangle, not just
  `feedback.*`; that would need a systemic lifetime handle or a journal clear, not a change in one
  command file.
- **`Engine::init()` has no re-entry guard** (`src/core/Engine.cpp:60-76`): a second call without
  `Engine::destroy()` overwrites `s_projectJournal` and `s_mixer` (leak, not a dangling pointer,
  since the old mixer is not deleted). Product code calls it once (`main.cpp:1501`, `:1650`); tests
  pair it with `Engine::destroy()`. Not touched here.
