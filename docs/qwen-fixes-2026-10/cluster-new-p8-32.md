# cluster new-p8-32 — `note.randomize` could jitter a note's start past its allowed end

Verdict: **FIXED**

## The bug (REAL)

`src/core/ControlCommandsNoteRandom.cpp:104-108` (the finding's lines, still current at HEAD
`23cd3568d9`):

    int jitteredPosition(int pos, double jitter, float unit)
    {
        const auto offset = ...;
        return static_cast<int>(std::clamp<std::int64_t>(pos + offset, 0, MaxSongLength));
    }

called once, from `rollNotes` (`:141`). The clamp bounds the note's **start** to
`0..MaxSongLength` and never looks at the note's **length**, so the note's END —
`position + length`, `Note::endPos()` at `include/Note.h:344-348` — can be written past the
song limit. `MaxSongLength = 9999 * DefaultTicksPerBar` = 1,919,808 ticks
(`include/Song.h:81`, `DefaultTicksPerBar = 192` at `include/TimePos.h:39`).

That end bound is a live contract in this tree, held by every other note verb that writes a
note's place:

* `note.edit`: `checkEndPosition` (`src/core/ControlCommandsNoteEdit.cpp:161-173`) refuses
  `position + length > MaxSongLength` with `InvalidArgs`, in 64 bits;
* `note.resize`: the same rule (`tests/src/core/NoteEditRangeTest.cpp:151-173`);
* `note.add_many`: the same rule (`tests/src/core/NoteShapeValidationTest.cpp:134-158`);
* `note.repeat`, `note.scale`: refused past the limit (`NoteToolsTest.cpp:280-290`,
  `NoteShapeValidationTest.cpp:160-186`);
* `note.move`: refused before anything changes, with the same wide-type end sum
  (`src/core/ControlCommandsNotes.cpp:262-270`).

`note.randomize` was the only note-position writer that could produce a state these verbs
refuse to create, and it reported it as a success. Reproduced by the RED run below: a legal
note whose end is exactly `MaxSongLength` (position `MaxSongLength - 10`, length 10) was rolled
to a start the old clamp allowed, and its `endPos()` came out past `MaxSongLength` — the failing
assertion is the end invariant itself (`NoteShapeValidationTest.cpp:231`).

## The fix

`src/core/ControlCommandsNoteRandom.cpp:98-117` and the single call site at `:150`:

* `jitteredPosition` now takes the note's `length` and clamps the start to
  `0 .. MaxSongLength - max(0, length)`, computed in `std::int64_t` like the existing sum, so
  the note's end can never pass the limit;
* the room is taken **per note**, so one note at the edge does not stop the others in the same
  roll moving (the fixture's second note proves it);
* only a POSITIVE length takes room away: a legacy negative-length step note (the engine still
  guards for those, `src/tracks/MidiClip.cpp:145`, `include/TimePos.h:112-114`) keeps exactly
  the bound it had, and a note longer than the song — only data saved by something else can hold
  one — is held at 0 instead of being clamped to a negative bound (`std::clamp` precondition);
* clamp, not refuse: the position roll already clamps at tick 0 ("never before tick 0"), because
  its position is a draw the engine maps into a range rather than a caller's explicit target — a
  verb with an explicit target refuses instead (`note.move`, `ControlCommandsNotes.cpp:262-270`).
  A typed refusal here would also reject the legitimate notes of the same roll because one of them
  is near the end (definition of done 4).

Untouched: no command was added or re-registered, no schema or description changed (the
`ControlCommandsSnapshot` canary test #998 passes on the unchanged snapshot), no header changed,
the handler still takes its ONE MidiClip journal checkpoint (`:382`) before the roll, and the
changed code is control-thread command code — nothing on the audio path, no allocation, lock,
wait or log added.

Siblings checked: `note.edit`/`note.resize`/`note.add_many`/`note.repeat`/`note.move` all hold the
same end limit and stay untouched; the `note.transform` family moves keys and velocities only
(`ControlCommandsNoteTransform.cpp`), never positions; `jitteredPosition` has exactly one caller
(`rollNotes`) and `rollNotes` exactly one (`randomize`).

## Regression proof

Test slot `randomizeKeepsANoteEndingInsideTheSongLimit`
(`tests/src/core/NoteShapeValidationTest.cpp:192-237`) — the existing file for "a note that would
end past the song limit"; a new test file was not needed, and the file stays at 266 code lines,
under the 500-line ratchet (log `gate-file-length-final.log`). The test builds a legal note whose end is
exactly the limit plus a control note with room, picks the seed by reading the engine's own
`NoteRandom::rollUnit` (so it drives the draw the handler makes, not a guess), rolls, and asserts
the end invariant, the clamped start and that the control note still moved. Deterministic: fixed
seed and fixed positions, no clock, no sleeps.

RED, with the product change reverted (log `test-9-reverted2.log`):

    FAIL!  : NoteShapeValidationTest::randomizeKeepsANoteEndingInsideTheSongLimit()
    'atLimit->endPos().getTicks() <= static_cast<tick_t>(limit)' returned FALSE.
    (note.randomize wrote a note whose end is past the song limit)
       Loc: [../../tests/src/core/NoteShapeValidationTest.cpp(231)]

GREEN with the fix (log `test-10-restored2.log`):
`PASS : NoteShapeValidationTest::randomizeKeepsANoteEndingInsideTheSongLimit()` and
`Totals: 13 passed, 0 failed`.

## Exact commands and EXIT codes

LOG = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-32.r1/logs`; every test command run
from `build/tests`, every build from the worktree root.

| step | command | EXIT | log |
|---|---|---|---|
| RED build (test only, unfixed product) | `cmake --build build --target NoteShapeValidationTest -j4` | 0 | `build-1-red.log` |
| RED run | `ctest -R '^NoteShapeValidationTest$' --output-on-failure` | **8** | `test-1-red.log` |
| GREEN build (first variant) | `cmake --build build --target NoteShapeValidationTest -j4` | 0 | `build-2-green.log` |
| GREEN run | `ctest -R '^NoteShapeValidationTest$' -V` | 0 | `test-2-green-verbose.log` |
| 4b patch of the product file only | `git diff -- src/core/ControlCommandsNoteRandom.cpp > LOG/fix.patch` | 0 | `fix.patch` (40 lines) |
| 4b reverse the product change | `git apply -R LOG/fix.patch` | 0 | — |
| 4b rebuild reverted | `cmake --build build --target NoteShapeValidationTest -j4` | 0 | `build-8-reverted2.log` |
| 4b run reverted (must FAIL) | `ctest -R '^NoteShapeValidationTest$' --output-on-failure` | **8** | `test-9-reverted2.log` |
| 4b restore | `git apply LOG/fix.patch` | 0 | — |
| 4b rebuild restored | `cmake --build build --target NoteShapeValidationTest -j4` | 0 | `build-9-restored2.log` |
| 4b run restored (must PASS) | `ctest -R '^NoteShapeValidationTest$' -V` | **0** | `test-10-restored2.log` |
| family + canary build | `cmake --build build -j4 --target zene NoteToolsTest ControlNoteScaleVerbsTest NoteRandomTest NoteEditRangeTest NoteCommandTransactionsTest NoteNoOpEditUndoStepTest ControlNoteNoOpUndoTest NoteSelectionIdentityTest ControlNoteExpressionCommandsTest NoteEditingCommandsTest ReversibilityContractTest ReversibilityUndoTest` | 0 | `build-10-family2.log` |
| family + canary run (14 tests) | `ctest -R '^(NoteShapeValidationTest\|NoteToolsTest\|ControlNoteScaleVerbsTest\|NoteRandomTest\|NoteEditRangeTest\|NoteCommandTransactionsTest\|NoteNoOpEditUndoStepTest\|ControlNoteNoOpUndoTest\|NoteSelectionIdentityTest\|ControlNoteExpressionCommandsTest\|NoteEditingCommandsTest\|ControlCommandsSnapshot\|ReversibilityContractTest\|ReversibilityUndoTest)$' --output-on-failure` | 0 | `test-11-family-final.log` |
| complexity ratchet (final code) | `PYTHONPATH=…/pylibs bash tests/complexity-gate.sh --check` | 0 | `gate-complexity-final.log` |
| file-length ratchet (final code) | `bash tests/file-length-gate.sh --check` | 0 | `gate-file-length-final.log` |
| gate wrapper | `FEATURE_CHECK_LOG_DIR=LOG/gates python3 …/qwen/feature_check.py <worktree>` | **1** (aborts, see Gates) | `gates-1.log`, `gates-2.log` |
| pre-submit check | `python3 …/qwen/submit_check.py <worktree> new-p8-32` | **1** (1 FAIL: the wrapper above) | `submit-check-1.log` |

The earlier RED/GREEN round (`build-3`…`test-4`) proved the same behaviour on the first variant of
the fix; the pair above is the final code (`fix.patch` regenerated from it).

## Gates

`feature_check.py` cannot print its table in this lane. It runs the six simple gates, then its
base-listing step runs
`git -C ~/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9…`,
which the bunny guard refuses (logs `gates-1.log`, `gates-2.log`):

    bunny-guard: 'git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...' is not
    allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12).
    subprocess.CalledProcessError: ... returned non-zero exit status 97.
    feature_check.py EXIT=1

`gates-2.log` is the same run with `lizard` on `PYTHONPATH`, so the abort is the checkout and not
the missing tool. The wrapper's cache for this base cannot be supplied either: its directory is
read-only here (`touch .../gate-baselines/.wtest` → `Read-only file system`), as is `~/.local/lib`
(`pip install --user lizard` → `OSError: [Errno 30] Read-only file system:
'/home/kruzzzzy/.local/lib'`, `pip-lizard.log`). Nothing was worked around and no gate input was
written by hand.

The base-listing comparison only ever REMOVES entries from the two ratchets' lists (a
`REGRESSION:` line is forgiven if it also exists at the base), and neither ratchet printed any
`REGRESSION:` line at all here, so both ratchet rows are PASS by the wrapper's own rule. Each gate
was therefore run directly, and each exit code below is the gate's own:

| gate | command | EXIT | log |
|---|---|---|---|
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 | `gate-fork-sources.log` |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 | `gate-all-sources-reproduce.log` |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 | `gate-no-upstream-regression.log` |
| check-namespace | `tests/scripted/check-namespace` | 0 | `gate-check-namespace.log` |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 | `gate-no-tautology.log` |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 | `gate-doc-figures.log` |
| complexity | `PYTHONPATH=…/pylibs bash tests/complexity-gate.sh --check` | 0 | `gate-complexity-final.log` |
| file-length | `bash tests/file-length-gate.sh --check` | 0 | `gate-file-length-final.log` |

`lizard` is not installed on this box and the jail is read-only at `~/.local/lib`
(`pip install --user lizard` → `OSError: [Errno 30] Read-only file system: '/home/kruzzzzy/.local/lib'`,
log `pip-lizard.log`), so the complexity gate was given the real tool from a writable target dir
(`pip install --target …/new-p8-32.r1/pylibs lizard`, EXIT 0, log `pip-lizard-2.log`) and run with
`PYTHONPATH` pointing at it: the gate itself is unmodified and measured the real files.

Registration: both changed files are already registered fork sources (`fork-sources-gate.sh`
PASS, 0 stale entries); no new product file and no inherited file was touched, so
`tests/upstream-modifications.txt` needs no row.

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it.** Yes:
  reverted `ctest -R '^NoteShapeValidationTest$'` EXIT=8 (`test-9-reverted2.log`, assertion at
  `NoteShapeValidationTest.cpp:231`), restored EXIT=0 (`test-10-restored2.log`, 13 passed).
* **The test is deterministic.** Fixed seed chosen by reading `NoteRandom::rollUnit` (a pure
  function of the seed and the note identity), fixed positions/lengths, no clock, no sleep, no
  thread. The seed is selected by the test itself from 1..64, so it does not depend on a
  hand-computed hash.
* **The fix is at the cause and complete.** `jitteredPosition` is the only place the roll maps
  the draw to ticks; it has one caller (`rollNotes`, `:150`) and `rollNotes` one (`randomize`,
  `:383`). The same end limit is enforced by `note.edit` (`ControlCommandsNoteEdit.cpp:161-173`),
  `note.resize`, `note.add_many` and `note.repeat`, which are unchanged and still pass
  (`test-11-family-final.log`). The bound is computed in `std::int64_t` like the sum it clamps.
* **No collateral damage.** Old projects: nothing in loading changed (no header, no schema, no
  serializer touched); a loaded note is only moved differently when its own end is at or near the
  limit. The limit itself stays reachable (a note may still end exactly at `MaxSongLength` — that
  is the fixture's starting state and it remains legal). A legacy negative-length note keeps its
  previous bound (`max(0, length)`), and a note longer than the song is held at 0 rather than
  clamped to a negative bound. Other notes in the same roll are unaffected (asserted).
* **Sibling commands.** `ControlCommandsNoteRandom.cpp` registers three ids: `note.random_seed_get`,
  `note.random_seed_set` and `note.randomize`. The seed pair only reads/writes `Song::midiSeed` and
  never a note position, so this clamp cannot affect it. The other 51 `note.*` ids live in other
  files; where one of them writes a note's place it enforces the same end limit in its own words
  (`note.edit` `ControlCommandsNoteEdit.cpp:161-173`, `note.move`
  `ControlCommandsNotes.cpp:262-270`, `note.resize`, `note.add_many`, `note.scale`, `note.repeat`).
  None of them was modified, so none of them changed behaviour, and every test that exercises the
  note verbs passes unchanged: `NoteEditingCommandsTest`, `NoteCommandTransactionsTest`,
  `NoteToolsTest`, `NoteEditRangeTest`, `NoteShapeValidationTest`,
  `ControlNoteExpressionCommandsTest`, `NoteNoOpEditUndoStepTest`, `ControlNoteNoOpUndoTest`,
  `ReversibilityContractTest`, `ControlCommandsSnapshot` (`test-11-family-final.log`).
* **Undo.** Unchanged: one `addJournalCheckPoint()` per call, as before (`:382`); no new control
  command, no new transaction field. `NoteNoOpEditUndoStepTest` and `ControlNoteNoOpUndoTest` PASS.
* **Audio thread.** Nothing added runs on it: the changed function is called from a control
  command handler on the control thread, and adds no allocation, lock, wait, log or signal.
* **Gates.** All eight gates PASS individually (table above). `feature_check.py` itself aborts at
  its base-listing `git checkout --detach`, refused by the bunny guard (exit 97 → wrapper exit 1,
  `gates-1.log` and `gates-2.log`), and its cache for this base cannot be written here (read-only
  `gate-baselines/` and `~/.local/lib`, logs in the Gates section). Building that cache by hand
  would be fabricating a gate input, so it is reported rather than worked around. This is the one
  FAIL the pre-submit check reports (`submit-check-1.log`):

      PASS  commits on the branch
      PASS  working tree clean
      PASS  report docs/qwen-fixes-2026-10/cluster-new-p8-32.md
      PASS  tests added or changed - tests/src/core/NoteShapeValidationTest.cpp
      FAIL  gates (feature_check.py)
      RESULT: FAIL - 1 item(s) to fix before submitting

  It is an environment limitation of this lane (guard + read-only jail), not a result of the
  change: the six simple gates print PASS in the same run's logs (`logs/gates/`), and both
  ratchets print `PASS (check mode: no regressions; baseline not written)`.
* **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, with the RED
  run above as the proof that the code at the finding's lines produced the out-of-range note.

## Other findings

* `groove.quantize`'s swing (`src/core/ControlCommandsGrooveEdit.cpp:319-327`) adds up to half a
  grid to a note's position AFTER the quantise preflight; whether that can push a note's start (or
  end) past `MaxSongLength` is a separate finding and was not investigated or changed here.
* The complexity gate depends on a `lizard` install that this jail cannot provide; every lane in
  this environment needs the tool pre-installed for `feature_check.py` to run.
